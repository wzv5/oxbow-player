#include "pch.h"

#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

#include <QOffscreenSurface>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>

#include "Logging.h"
#include "mpvbridge/MpvController.h"
#include "ui/GlVideoSurface.h"

namespace {

using Clock = std::chrono::steady_clock;

// 一帧最多被提前到这里交给渲染方：video-timing-offset 的取值上界是 1.0s，比这更大的
// 提前量只可能是单位或基准与假设不符，此时按"立即可见"处理，绝不让期限把画面冻住
constexpr int64_t kMaxPresentLeadNs = 1000000000;

inline int msUntil(const Clock::time_point &when, const Clock::time_point &now) {
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(when - now).count();
    return ns > 0 ? int(ns / 1000000) + 1 : 0;
}

struct GlFrame {
    int index = -1;
    GLuint texture = 0;
    GLsync fence = nullptr;
    // 队列里最近一个未到期帧的剩余时长：GUI 据此定时再取一次，否则到点没人唤它
    int waitMs = 0;
};

enum class BufferState { Free, Rendering, Queued, Displayed };

struct GlBuffer {
    GLuint fbo = 0;
    GLuint texture = 0;
    GLsync fence = nullptr;
    // GUI 合成读完纹理后才置入：worker 复用这块纹理前先等它信号，避免上一帧
    // 还在被合成器采样时就被新的渲染覆盖
    GLsync readFence = nullptr;
    QSize size;
    Clock::time_point deadline;
    BufferState state = BufferState::Free;
};

// 三块池：一块在屏、最多两块待播、余下可写；到期才上屏，过期作废
class GlFrameQueue {
  public:
    GlBuffer &workerBuffer(int index) { return m_buffers[index]; }
    std::array<GlBuffer, 3> &allBuffers() { return m_buffers; }

    int takeRenderTarget(const Clock::time_point &now) {
        std::lock_guard lock(m_mutex);
        const int count = int(m_buffers.size());
        for (int step = 0; step < count; ++step) {
            const int i = (m_nextCandidate + step) % count;
            if (m_buffers[i].state == BufferState::Free) {
                m_nextCandidate = (i + 1) % count;
                m_buffers[i].state = BufferState::Rendering;
                return i;
            }
        }
        int stalest = -1;
        for (int i = 0; i < count; ++i) {
            auto &buffer = m_buffers[i];
            if (buffer.state != BufferState::Queued)
                continue;
            if (stalest < 0 || buffer.deadline < m_buffers[stalest].deadline)
                stalest = i;
        }
        if (stalest < 0 || m_buffers[stalest].deadline > now)
            return -1;
        m_nextCandidate = (stalest + 1) % count;
        m_buffers[stalest].state = BufferState::Rendering;
        return stalest;
    }

    void release(int index) {
        if (index < 0 || index >= int(m_buffers.size()))
            return;
        std::lock_guard lock(m_mutex);
        auto &buffer = m_buffers[index];
        if (buffer.state == BufferState::Rendering)
            buffer.state = BufferState::Free; // 未发布的块 fence 不会被 GUI 取走，复用时回收
    }

    void publish(int index, const Clock::time_point &deadline) {
        std::lock_guard lock(m_mutex);
        auto &buffer = m_buffers[index];
        buffer.deadline = deadline;
        buffer.state = BufferState::Queued;
    }

    // compositorContext 即 GUI paintGL 的 current context；无 sync 能力时当场 flush/finish
    GlFrame acquire(const Clock::time_point &now, QOpenGLContext *compositorContext) {
        std::lock_guard lock(m_mutex);
        int chosen = -1;
        int waitMs = 0;
        const int count = int(m_buffers.size());
        for (int i = 0; i < count; ++i) {
            auto &buffer = m_buffers[i];
            if (buffer.state != BufferState::Queued)
                continue;
            if (buffer.deadline > now) {
                const int remaining = msUntil(buffer.deadline, now);
                if (waitMs == 0 || remaining < waitMs)
                    waitMs = remaining;
                continue;
            }
            if (chosen < 0 || buffer.deadline >= m_buffers[chosen].deadline)
                chosen = i;
        }
        if (chosen >= 0) {
            for (int i = 0; i < count; ++i) {
                auto &buffer = m_buffers[i];
                if (buffer.state == BufferState::Queued && i != chosen &&
                    buffer.deadline <= m_buffers[chosen].deadline)
                    buffer.state = BufferState::Free; // 过期未播，fence 复用时回收
            }
            if (m_displayed >= 0 && m_displayed != chosen) {
                armConsumerFence(compositorContext, m_buffers[m_displayed]);
                m_buffers[m_displayed].state = BufferState::Free;
            }
            m_displayed = chosen;
            auto &buffer = m_buffers[chosen];
            buffer.state = BufferState::Displayed;
            return {chosen, buffer.texture, buffer.fence, waitMs};
        }
        if (m_displayed < 0) {
            GlFrame empty; // index 默认 -1：一块都还没上过屏
            empty.waitMs = waitMs;
            return empty;
        }
        auto &buffer = m_buffers[m_displayed];
        return {m_displayed, buffer.texture, buffer.fence, waitMs}; // fence 已随上次绘制回收
    }

    void fenceRetired(int index, GLsync fence) {
        std::lock_guard lock(m_mutex);
        if (index >= 0 && index < int(m_buffers.size()) && m_buffers[index].fence == fence)
            m_buffers[index].fence = nullptr;
    }

  private:
    // GUI 侧在释放旧在屏块时调用：把"此前所有合成命令已读完这张纹理"记成 fence
    static void armConsumerFence(QOpenGLContext *current, GlBuffer &buffer) {
        if (!current)
            return;
        auto *extra = current->extraFunctions();
        if (extra) {
            if (buffer.readFence)
                extra->glDeleteSync(buffer.readFence);
            // 先摆 fence 再 flush：flush 才会把 fence 命令提交给 GPU，worker 侧
            // glWaitSync 等到的对象才有机会发信号
            buffer.readFence = extra->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            current->functions()->glFlush();
        }
        if (!buffer.readFence)
            current->functions()->glFinish(); // 无 sync 能力时当场等合成读完
    }

    std::array<GlBuffer, 3> m_buffers;
    std::mutex m_mutex;
    int m_nextCandidate = 0;
    int m_displayed = -1;
};

// render context、离屏 context 与 GL 对象都归 worker 线程；帧队列跨线程共享
class GlRenderWorker : public QObject {
  public:
    GlRenderWorker(std::function<void()> frameReady, std::function<void()> contextLost,
                   QObject *parent = nullptr)
        : QObject(parent), m_frameReady(std::move(frameReady)),
          m_contextLost(std::move(contextLost)) {}
    ~GlRenderWorker() override { shutdown(); }

    bool initialize(mpv_handle *handle, QOpenGLContext *shareContext, const QSize &devicePx);
    // 幂等：detach、context 丢失、initialize 失败三条路共用同一套回收
    void shutdown();
    // forced：无新帧也按当前帧重画一次（resize 后按新尺寸重出现画面）
    void renderFrame(bool forced = false);
    void setViewportSize(const QSize &devicePx);
    void setHidden(bool hidden);
    GlFrame acquireFrame();
    void fenceRetired(int index, GLsync fence);

  private:
    static void *getProcAddress(void *ctx, const char *name);
    static void updateCallback(void *ctx);

    // context 在 initialize 里常驻本线程，逐帧只做一次指针比对；被外部 detach 过则补挂
    bool ensureCurrent() const;
    void clearUpdateCallback();
    void releaseGlObjects(GlBuffer &buffer);
    void dropFence(GlBuffer &buffer);
    void dropReadFence(GlBuffer &buffer);
    void waitForConsumer(GlBuffer &buffer);
    bool ensureBufferSize(GlBuffer &buffer, const QSize &size);
    // 以 SKIP_RENDERING 消费一帧：不产生画面，但解开 mpv VO 线程的 flip_page 等待
    void consumeFrameWithoutRendering();
    void onContextAboutToBeDestroyed();

    std::function<void()> m_frameReady;
    std::function<void()> m_contextLost;
    mpv_handle *m_handle = nullptr;
    mpv_render_context *m_renderCtx = nullptr;
    std::unique_ptr<QOpenGLContext> m_context;
    std::unique_ptr<QOffscreenSurface> m_surface;
    QMetaObject::Connection m_contextLossConnection;
    GlFrameQueue m_frames;
    QSize m_viewportSize;
    std::atomic<bool> m_hidden{false};
    std::atomic<bool> m_wakeupPosted{false};
    bool m_shuttingDown = false;
    bool m_loggedFirstFrame = false;
    bool m_loggedBadLead = false;
};

void *GlRenderWorker::getProcAddress(void *ctx, const char *name) {
    auto *context = static_cast<QOpenGLContext *>(ctx);
    return context ? reinterpret_cast<void *>(context->getProcAddress(name)) : nullptr;
}

void GlRenderWorker::updateCallback(void *ctx) {
    auto *worker = static_cast<GlRenderWorker *>(ctx);
    // 合并同一轮内的多次唤醒：render 内 update() 一次即覆盖全部待办（render.h 明文允许）
    if (worker->m_wakeupPosted.exchange(true))
        return;
    QMetaObject::invokeMethod(
        worker,
        [worker] {
            worker->m_wakeupPosted = false;
            worker->renderFrame();
        },
        Qt::QueuedConnection);
}

bool GlRenderWorker::ensureCurrent() const {
    if (!m_context || !m_surface)
        return false;
    if (QOpenGLContext::currentContext() == m_context.get())
        return true;
    return m_context->makeCurrent(m_surface.get());
}

void GlRenderWorker::dropFence(GlBuffer &buffer) {
    if (buffer.fence) {
        if (auto *extra = m_context ? m_context->extraFunctions() : nullptr)
            extra->glDeleteSync(buffer.fence);
        buffer.fence = nullptr;
    }
}

void GlRenderWorker::dropReadFence(GlBuffer &buffer) {
    if (buffer.readFence) {
        if (auto *extra = m_context ? m_context->extraFunctions() : nullptr)
            extra->glDeleteSync(buffer.readFence);
        buffer.readFence = nullptr;
    }
}

// 复用的纹理可能还被合成器采样：等 GUI 侧摆好的 readFence 信号后再往里写
void GlRenderWorker::waitForConsumer(GlBuffer &buffer) {
    if (!buffer.readFence)
        return;
    if (auto *extra = m_context ? m_context->extraFunctions() : nullptr)
        extra->glWaitSync(buffer.readFence, 0, GL_TIMEOUT_IGNORED);
    dropReadFence(buffer);
}

void GlRenderWorker::releaseGlObjects(GlBuffer &buffer) {
    if (m_context) {
        if (buffer.fence)
            dropFence(buffer);
        dropReadFence(buffer);
        auto *f = m_context->functions();
        if (buffer.texture)
            f->glDeleteTextures(1, &buffer.texture);
        if (buffer.fbo)
            f->glDeleteFramebuffers(1, &buffer.fbo);
    }
    buffer = {};
}

bool GlRenderWorker::ensureBufferSize(GlBuffer &buffer, const QSize &size) {
    if (buffer.size == size && buffer.fbo)
        return true;
    auto *f = m_context->functions();
    dropFence(buffer);
    dropReadFence(buffer);
    if (buffer.texture)
        f->glDeleteTextures(1, &buffer.texture);
    if (buffer.fbo)
        f->glDeleteFramebuffers(1, &buffer.fbo);
    const BufferState state = buffer.state;
    buffer = {};
    buffer.size = size;
    buffer.state = state; // 取用时的归属不能被重建冲掉

    f->glGenTextures(1, &buffer.texture);
    f->glBindTexture(GL_TEXTURE_2D, buffer.texture);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    f->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size.width(), size.height(), 0, GL_RGBA,
                    GL_UNSIGNED_BYTE, nullptr);

    f->glGenFramebuffers(1, &buffer.fbo);
    f->glBindFramebuffer(GL_FRAMEBUFFER, buffer.fbo);
    f->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, buffer.texture,
                              0);
    const GLenum status = f->glCheckFramebufferStatus(GL_FRAMEBUFFER);
    f->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        releaseGlObjects(buffer);
        return false;
    }
    return true;
}

bool GlRenderWorker::initialize(mpv_handle *handle, QOpenGLContext *shareContext,
                                const QSize &devicePx) {
    if (m_renderCtx || !handle || !shareContext)
        return false;

    m_handle = handle;
    m_viewportSize = devicePx;
    m_surface = std::make_unique<QOffscreenSurface>();
    m_surface->setFormat(shareContext->format());
    m_context = std::make_unique<QOpenGLContext>();
    if (QScreen *shareScreen = shareContext->screen()) {
        m_surface->setScreen(shareScreen);
        m_context->setScreen(shareScreen);
    }
    m_context->setFormat(shareContext->format());
    m_context->setShareContext(shareContext);
    m_surface->create();
    // context 自本线程 create 起常驻 current，直到 shutdown：每帧 makeCurrent /
    // doneCurrent 会让驱动反复切地址空间，且 doneCurrent 隐含 flush
    if (!m_context->create() || !m_context->makeCurrent(m_surface.get())) {
        shutdown();
        return false;
    }

    auto *gl = m_context->functions();
    OXBOW_LOG_DEBUG() << "OpenGL renderer="
                      << reinterpret_cast<const char *>(gl->glGetString(GL_RENDERER))
                      << " vendor=" << reinterpret_cast<const char *>(gl->glGetString(GL_VENDOR))
                      << " version=" << reinterpret_cast<const char *>(gl->glGetString(GL_VERSION));

    mpv_opengl_init_params init{};
    init.get_proc_address = &GlRenderWorker::getProcAddress;
    init.get_proc_address_ctx = m_context.get();
    int advancedControl = 1;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advancedControl},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &init},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    if (mpv_render_context_create(&m_renderCtx, m_handle, params) < 0) {
        shutdown();
        return false;
    }
    mpv_render_context_set_update_callback(
        m_renderCtx, [](void *ctx) { updateCallback(ctx); }, this);
    m_contextLossConnection = connect(
        m_context.get(), &QOpenGLContext::aboutToBeDestroyed, this,
        [this] { onContextAboutToBeDestroyed(); }, Qt::DirectConnection);
    return true;
}

void GlRenderWorker::clearUpdateCallback() {
    if (m_renderCtx)
        mpv_render_context_set_update_callback(m_renderCtx, nullptr, nullptr);
}

void GlRenderWorker::shutdown() {
    m_shuttingDown = true;
    disconnect(m_contextLossConnection);
    clearUpdateCallback();
    if (m_renderCtx) {
        if (ensureCurrent()) {
            mpv_render_context_free(m_renderCtx);
        } else {
            OXBOW_LOG_ERROR() << "OpenGL detach failed: worker context is not current";
        }
        m_renderCtx = nullptr;
    }
    if (m_context) {
        if (ensureCurrent()) {
            for (auto &buffer : m_frames.allBuffers())
                releaseGlObjects(buffer);
            m_context->doneCurrent();
        }
        m_context.reset();
    }
    m_surface.reset();
    m_handle = nullptr;
}

void GlRenderWorker::setViewportSize(const QSize &devicePx) { m_viewportSize = devicePx; }

void GlRenderWorker::setHidden(bool hidden) { m_hidden = hidden; }

void GlRenderWorker::consumeFrameWithoutRendering() {
    if (!m_renderCtx)
        return;
    int skip = 1;
    mpv_render_param params[] = {{MPV_RENDER_PARAM_SKIP_RENDERING, &skip},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_context_render(m_renderCtx, params);
}

void GlRenderWorker::renderFrame(bool forced) {
    if (m_shuttingDown || !m_renderCtx || !ensureCurrent())
        return;

    const uint64_t updateFlags = mpv_render_context_update(m_renderCtx);
    const bool hasFrame = (updateFlags & MPV_RENDER_UPDATE_FRAME) != 0;
    if (!hasFrame && !forced)
        return;

    // 无有效目标也必须把帧消费掉：mpv 的 flip_page 会阻塞到 200ms 超时才丢帧自走
    // （vo_libmpv.c），每命中一次就是一段肉眼可见的卡顿
    const auto drop = [&] {
        if (hasFrame)
            consumeFrameWithoutRendering();
    };
    const QSize size = m_viewportSize; // 尺寸只在 worker 线程写（setViewportSize 排队至此）
    if (m_hidden.load() || size.isEmpty()) {
        drop();
        return;
    }

    // 到期时刻取 target_time（纳秒，与 mpv_get_time_ns 同基）；redraw 帧与 target_time=0 立即可见
    const auto now = Clock::now();
    Clock::time_point deadline = now;
    mpv_render_frame_info info{};
    if (mpv_render_context_get_info(m_renderCtx, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) == 0 &&
        (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) &&
        !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW) && info.target_time > 0) {
        const int64_t leadNs = info.target_time - mpv_get_time_ns(m_handle);
        if (leadNs > kMaxPresentLeadNs) {
            if (!m_loggedBadLead) {
                m_loggedBadLead = true;
                OXBOW_LOG_WARNING() << "unexpected mpv frame lead " << leadNs
                                    << "ns; presenting frames without timing";
            }
        } else if (leadNs > 0) {
            deadline = now + std::chrono::nanoseconds(leadNs);
        }
    }

    const int index = m_frames.takeRenderTarget(now);
    if (index < 0) {
        drop();
        return;
    }

    auto &buffer = m_frames.workerBuffer(index);
    waitForConsumer(buffer);
    if (!ensureBufferSize(buffer, size)) {
        m_frames.release(index);
        drop();
        return;
    }
    dropFence(buffer); // 未被 GUI 取走的旧 fence 由本线程就地回收

    auto *f = m_context->functions();
    f->glBindFramebuffer(GL_FRAMEBUFFER, buffer.fbo);
    f->glViewport(0, 0, size.width(), size.height());
    int flip = 1;
    int block = 0;
    mpv_opengl_fbo fbo{static_cast<int>(buffer.fbo), size.width(), size.height(), 0};
    mpv_render_param params[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
                                 {MPV_RENDER_PARAM_FLIP_Y, &flip},
                                 {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    const int rc = mpv_render_context_render(m_renderCtx, params);
    f->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (rc < 0) {
        // get_target_size 一类早退的失败不清 next_frame，补一次 SKIP 确保消费
        m_frames.release(index);
        drop();
        return;
    }

    if (auto *extra = m_context->extraFunctions())
        buffer.fence = extra->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    f->glFlush();
    if (!buffer.fence)
        f->glFinish(); // 无 sync 能力时退化为 CPU 侧等齐

    if (!m_loggedFirstFrame) {
        OXBOW_LOG_DEBUG() << "OpenGL first frame: size=" << size
                          << " buffers=" << int(m_frames.allBuffers().size());
        m_loggedFirstFrame = true;
    }
    m_frames.publish(index, deadline);
    if (m_frameReady)
        m_frameReady();
}

// 由 GUI paintGL 直接调用（不排队到 worker）：取帧要读合成 context 并摆 consumer fence，
// 队列状态本身由 m_frames 的 mutex 保护。worker 侧只经 take/publish/release 进出。
GlFrame GlRenderWorker::acquireFrame() {
    return m_frames.acquire(Clock::now(), QOpenGLContext::currentContext());
}

void GlRenderWorker::fenceRetired(int index, GLsync fence) { m_frames.fenceRetired(index, fence); }

void GlRenderWorker::onContextAboutToBeDestroyed() {
    if (m_shuttingDown)
        return; // shutdown 自己销毁 context，走完整回收路径
    m_shuttingDown = true;
    disconnect(m_contextLossConnection);
    clearUpdateCallback();
    if (m_renderCtx) {
        if (ensureCurrent()) {
            mpv_render_context_free(m_renderCtx);
        } else {
            OXBOW_LOG_ERROR() << "OpenGL context lost before render context cleanup";
        }
        m_renderCtx = nullptr;
    }
    // context 正由持有者销毁，shutdown 收尾时不得再触碰这个指针
    m_context.release();
    if (m_contextLost)
        m_contextLost();
}

class GlCompositorWidget : public QOpenGLWidget {
  public:
    explicit GlCompositorWidget(QWidget *parent = nullptr) : QOpenGLWidget(parent) {
        m_presentTimer.setSingleShot(true);
        connect(&m_presentTimer, &QTimer::timeout, this, [this] { update(); });
    }
    ~GlCompositorWidget() override {
        if (!m_program && !m_vbo && !m_vao)
            return;
        makeCurrent();
        m_program.reset();
        m_vbo.reset();
        m_vao.reset();
        doneCurrent();
    }

    std::function<GlFrame()> acquireFrame;
    std::function<void(int, GLsync)> fenceRetired;
    std::function<void(const QSize &)> viewportChanged;
    bool isReady() const { return m_ready; }

  protected:
    void initializeGL() override {
        // context 重建时 initializeGL 会再次进来：旧资源先按旧 context 释放，避免
        // 覆盖指针后泄漏，也避免新初始化失败时 m_ready 仍停在旧值
        m_ready = false;
        m_program.reset();
        m_vbo.reset();
        m_vao.reset();

        m_program = std::make_unique<QOpenGLShaderProgram>();
        if (!m_program->addShaderFromSourceCode(QOpenGLShader::Vertex,
                                                "#version 150 core\n"
                                                "in vec2 a_position;\n"
                                                "in vec2 a_texCoord;\n"
                                                "out vec2 v_texCoord;\n"
                                                "void main(){ gl_Position = vec4(a_position, 0.0, "
                                                "1.0); v_texCoord = a_texCoord; }")) {
            OXBOW_LOG_WARNING() << "OpenGL compositor vertex shader failed:" << m_program->log();
            return;
        }
        if (!m_program->addShaderFromSourceCode(
                QOpenGLShader::Fragment,
                "#version 150 core\n"
                "uniform sampler2D u_texture;\n"
                "in vec2 v_texCoord;\n"
                "out vec4 fragColor;\n"
                "void main(){ fragColor = texture(u_texture, v_texCoord); }")) {
            OXBOW_LOG_WARNING() << "OpenGL compositor fragment shader failed:" << m_program->log();
            return;
        }
        // GLSL 150 没有 layout(location)；属性索引在 link 前显式指定，与下方 VBO 布局对齐
        m_program->bindAttributeLocation("a_position", 0);
        m_program->bindAttributeLocation("a_texCoord", 1);
        if (!m_program->link()) {
            OXBOW_LOG_WARNING() << "OpenGL compositor shader link failed:" << m_program->log();
            return;
        }
        static const float vertices[] = {-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1};
        m_vao = std::make_unique<QOpenGLVertexArrayObject>();
        if (!m_vao->create()) {
            OXBOW_LOG_WARNING() << "OpenGL compositor VAO creation failed";
            return;
        }
        m_vao->bind();
        m_vbo = std::make_unique<QOpenGLBuffer>(QOpenGLBuffer::VertexBuffer);
        if (!m_vbo->create()) {
            OXBOW_LOG_WARNING() << "OpenGL compositor VBO creation failed";
            m_vao->release();
            return;
        }
        m_vbo->bind();
        m_vbo->allocate(vertices, sizeof(vertices));
        if (m_vbo->size() <= 0) {
            OXBOW_LOG_WARNING() << "OpenGL compositor VBO allocation failed";
            m_vbo->release();
            m_vao->release();
            return;
        }
        m_program->enableAttributeArray(0);
        m_program->enableAttributeArray(1);
        m_program->setAttributeBuffer(0, GL_FLOAT, 0, 2, 4 * sizeof(float));
        m_program->setAttributeBuffer(1, GL_FLOAT, 2 * sizeof(float), 2, 4 * sizeof(float));
        m_vbo->release();
        m_vao->release();
        m_ready = true;
        OXBOW_LOG_DEBUG() << "OpenGL compositor initialized";
    }

    // QOpenGLWidget 传的是逻辑尺寸，离屏目标要用设备像素
    void resizeGL(int w, int h) override {
        if (viewportChanged)
            viewportChanged(QSize(w, h) * devicePixelRatioF());
    }

    void paintGL() override {
        auto *context = QOpenGLContext::currentContext();
        auto *f = context ? context->functions() : nullptr;
        if (!f || !m_ready)
            return;
        f->glViewport(0, 0, width() * devicePixelRatioF(), height() * devicePixelRatioF());
        f->glClearColor(0, 0, 0, 1);
        f->glClear(GL_COLOR_BUFFER_BIT);

        const GlFrame frame = acquireFrame ? acquireFrame() : GlFrame{};
        if (frame.waitMs > 0)
            m_presentTimer.start(frame.waitMs); // 到点回来取下一帧
        else
            m_presentTimer.stop();
        if (frame.index < 0 || !frame.texture)
            return;
        if (frame.fence) {
            if (auto *extra = context->extraFunctions()) {
                extra->glWaitSync(frame.fence, 0, GL_TIMEOUT_IGNORED);
                extra->glDeleteSync(frame.fence);
            } else {
                f->glFinish(); // 无 sync 能力时退化为 CPU 侧等齐
            }
            if (fenceRetired)
                fenceRetired(frame.index, frame.fence);
        }

        f->glDisable(GL_DEPTH_TEST);
        f->glDisable(GL_BLEND);
        f->glDisable(GL_SCISSOR_TEST);
        f->glActiveTexture(GL_TEXTURE0);
        f->glBindTexture(GL_TEXTURE_2D, frame.texture);
        m_program->bind();
        m_program->setUniformValue("u_texture", 0);
        m_vao->bind();
        f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        m_vao->release();
        m_program->release();
    }

  private:
    std::unique_ptr<QOpenGLShaderProgram> m_program;
    std::unique_ptr<QOpenGLBuffer> m_vbo;
    std::unique_ptr<QOpenGLVertexArrayObject> m_vao;
    QTimer m_presentTimer;
    bool m_ready = false;
};

QSize deviceSizeOf(const QWidget *widget) {
    return widget ? widget->size() * widget->devicePixelRatioF() : QSize();
}

} // namespace

class GlVideoSurface::Impl {
  public:
    explicit Impl(GlVideoSurface *surface) : q(surface) {
        q->setMouseTracking(true);
        createCompositor();
    }

    ~Impl() {
        releaseResources();
        removeEventFilters();
    }

    // 过滤器只能在 m_impl 赋值完成后装：QOpenGLWidget 构造会同步给父链发事件，
    // 过早装会让 GlVideoSurface::eventFilter 在 Impl 尚未就位时解引用 m_impl
    void installEventFilters() {
        q->installEventFilter(q);
        if (q->window() != q)
            q->window()->installEventFilter(q);
    }
    void removeEventFilters() {
        if (q->window() != q)
            q->window()->removeEventFilter(q);
        q->removeEventFilter(q);
    }

    void setViewportSize(const QSize &size) {
        if (m_viewportSize == size)
            return;
        m_viewportSize = size;
        if (!m_worker)
            return;
        QMetaObject::invokeMethod(
            m_worker,
            [worker = m_worker, size] {
                worker->setViewportSize(size);
                // 新尺寸下重画当前帧：mpv 无新帧时 render 会取
                // cur_frame 重绘，不留 resize 后的黑块
                worker->renderFrame(true);
            },
            Qt::QueuedConnection);
        q->update();
    }

    void updateHiddenState(bool forceOnShow = true) {
        const bool hidden = !q->isVisible() || q->window()->isMinimized();
        if (m_worker)
            m_worker->setHidden(hidden);
        // 隐藏期 worker 只以 SKIP 排空，当前帧不会被发布；恢复可见时没有新帧可等，
        // 必须让 worker 用当前帧补一次，否则暂停态恢复只能看到隐藏前的旧纹理
        if (forceOnShow && m_hiddenState && !hidden && m_worker) {
            QMetaObject::invokeMethod(
                m_worker, [worker = m_worker] { worker->renderFrame(true); }, Qt::QueuedConnection);
        }
        m_hiddenState = hidden;
    }

    bool attach(mpv_handle *handle) {
        if (m_attached)
            return true;
        bool pending = false;
        if (!ensureCompositor(&pending)) {
            if (pending) {
                // context 还没建不是失败：保留合成面，调用方稍后重试
                m_attachPending = true;
                return false;
            }
            releaseResources(); // 真失败才收掉已建的合成面，下一次 attach 从干净状态重建
            return false;
        }
        m_attachPending = false;

        const QString savedVo = savedVoValue(handle);
        OXBOW_LOG_DEBUG() << "OpenGL attach options: vo=" << savedVo;
        // 合成控件的 context 与尺寸都在 GUI 线程读定，随值传给 worker 线程：跨线程读
        // QWidget 成员不是线程安全的
        QOpenGLContext *shareContext = m_compositor->context();
        const QSize viewport = m_viewportSize;

        QPointer<GlCompositorWidget> compositor = m_compositor;
        QPointer<GlVideoSurface> surface = q;
        m_thread = new QThread(q);
        m_thread->start(QThread::HighPriority);
        if (!m_thread->isRunning()) {
            releaseResources(); // 线程起不来就不用造 worker，并收掉本轮合成面
            return false;
        }
        m_worker = new GlRenderWorker(
            [compositor] {
                if (compositor)
                    QMetaObject::invokeMethod(
                        compositor,
                        [compositor] {
                            if (compositor)
                                compositor->update();
                        },
                        Qt::QueuedConnection);
            },
            [surface] {
                if (surface)
                    QMetaObject::invokeMethod(
                        surface,
                        [surface] {
                            if (surface)
                                surface->handleContextLost();
                        },
                        Qt::QueuedConnection);
            });
        m_worker->moveToThread(m_thread);
        connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);

        bool workerReady = false;
        QMetaObject::invokeMethod(
            m_worker,
            [&, worker = m_worker, shareContext, viewport] {
                workerReady = worker->initialize(handle, shareContext, viewport);
            },
            Qt::BlockingQueuedConnection);
        if (!workerReady) {
            releaseResources();
            return false;
        }

        const bool voSet = mpv_set_property_string(handle, "vo", "libmpv") >= 0;
        const QString voReadback = voSet ? MpvController::propertyString(handle, "vo") : QString();
        if (!voSet || voReadback != QLatin1String("libmpv")) {
            releaseResources();
            const QByteArray savedVoUtf8 = savedVo.toUtf8();
            const int restoreError = mpv_set_property_string(handle, "vo", savedVoUtf8.constData());
            if (restoreError < 0)
                OXBOW_LOG_ERROR() << "OpenGL attach failed and original vo could not be restored";
            else
                OXBOW_LOG_WARNING() << "OpenGL attach failed; original video output restored";
            return false;
        }

        m_attached = true;
        // 可见时 attach 自己补首帧；先只同步 hidden 状态，避免和"隐藏期恢复"的补帧叠成两帧
        updateHiddenState(false);
        if (!m_hiddenState) {
            QMetaObject::invokeMethod(
                m_worker, [worker = m_worker] { worker->renderFrame(true); }, Qt::QueuedConnection);
        }
        return true;
    }

    bool attachPending() const { return m_attachPending; }

    void detach() {
        m_attachPending = false;
        if (!m_attached && !m_thread && !m_worker)
            return;
        stopWorker(); // 只停 worker，合成控件留着给下一次 attach 复用
        // 复用前必须清掉上一场最后一帧，否则缩略图下一次悬停会先闪一帧旧画面
        if (m_compositor)
            m_compositor->update();
        m_attached = false;
    }

    // 只在本面放弃时销毁合成控件；普通 detach 保留供下次复用
    void releaseResources() {
        detach();
        dropCompositor();
    }

    // context 丢失信号排队到 GUI 后，合成面可能已经换了新 context；旧 context 的
    // 迟到消息不得把新面拆掉
    void releaseResourcesIfContext(QOpenGLContext *lostContext) {
        if (lostContext && m_compositorContext && m_compositorContext != lostContext)
            return;
        releaseResources();
    }

  private:
    // options/vo 缺键时（未在 cmdline / conf 出现）回读 vo 的当前值；mpv 的缺省 vo 是
    // gpu，读不到也不能拿 gpu-next 当回滚目标
    QString savedVoValue(mpv_handle *handle) {
        QString value = MpvController::propertyString(handle, "options/vo");
        if (value.isEmpty())
            value = MpvController::propertyString(handle, "vo");
        return value.isEmpty() ? QStringLiteral("gpu") : value;
    }

    void dropCompositor() {
        // 连接对象 disconnect 后不自清空；连同 QPointer 一起重置，重建合成面时才不会
        // 沿用旧 context 的接线
        disconnect(m_compositorContextConnection);
        m_compositorContextConnection = QMetaObject::Connection();
        m_compositorContext = nullptr;
        delete m_compositor;
        m_compositor = nullptr;
    }

    void createCompositor() {
        if (m_compositor)
            return;
        m_compositor = new GlCompositorWidget(q);
        m_compositor->setFocusPolicy(Qt::NoFocus);
        m_compositor->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_compositor->acquireFrame = [this] {
            return m_worker ? m_worker->acquireFrame() : GlFrame{};
        };
        m_compositor->fenceRetired = [this](int index, GLsync fence) {
            if (m_worker)
                m_worker->fenceRetired(index, fence);
        };
        m_compositor->viewportChanged = [this](const QSize &size) { setViewportSize(size); };
        auto *layout = qobject_cast<QVBoxLayout *>(q->layout());
        if (!layout) {
            layout = new QVBoxLayout(q);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
        }
        layout->addWidget(m_compositor);
        m_compositor->show();
    }

    // pending 为真表示 context 尚未初始化完成，不是失败；调用方应稍后重试，不得回退
    bool ensureCompositor(bool *pending = nullptr) {
        if (pending)
            *pending = false;
        createCompositor();
        QOpenGLContext *context = m_compositor->context();
        if (!context) {
            if (pending)
                *pending = true;
            m_compositor->update();
            return false;
        }
        if (!context->isValid()) {
            OXBOW_LOG_WARNING() << "OpenGL compositor context unavailable";
            return false;
        }
        if (!m_compositor->isReady()) {
            OXBOW_LOG_WARNING() << "OpenGL compositor initialization failed";
            return false;
        }
        if (m_compositorContext != context) {
            disconnect(m_compositorContextConnection);
            m_compositorContextConnection = QMetaObject::Connection();
            m_compositorContext = context;
            m_compositorContextConnection = connect(
                context, &QOpenGLContext::aboutToBeDestroyed, q,
                [this, context] {
                    QMetaObject::invokeMethod(
                        q,
                        [surface = q, context] {
                            if (surface)
                                surface->handleContextLost(context);
                        },
                        Qt::QueuedConnection);
                },
                Qt::DirectConnection);
        }
        const QSize compositorSize = deviceSizeOf(m_compositor);
        m_viewportSize = compositorSize.isEmpty() ? deviceSizeOf(q) : compositorSize;
        return true;
    }

    void stopWorker() {
        if (m_worker && m_thread && m_thread->isRunning()) {
            QMetaObject::invokeMethod(
                m_worker, [worker = m_worker] { worker->shutdown(); },
                Qt::BlockingQueuedConnection);
        }
        if (m_thread) {
            m_thread->quit();
            m_thread->wait();
            delete m_thread;
            m_thread = nullptr;
        }
        m_worker = nullptr;
    }

    GlVideoSurface *q;
    QPointer<GlCompositorWidget> m_compositor;
    QThread *m_thread = nullptr;
    GlRenderWorker *m_worker = nullptr;
    QPointer<QOpenGLContext> m_compositorContext;
    QMetaObject::Connection m_compositorContextConnection;
    QSize m_viewportSize;
    bool m_attached = false;
    bool m_attachPending = false;
    bool m_hiddenState = false;
};

GlVideoSurface::GlVideoSurface(QWidget *parent)
    : VideoSurface(parent), m_impl(std::make_unique<Impl>(this)) {
    m_impl->installEventFilters();
}

GlVideoSurface::~GlVideoSurface() = default;

bool GlVideoSurface::attach(mpv_handle *handle, WId nativeHandle) {
    Q_UNUSED(nativeHandle);
    return m_impl->attach(handle);
}

bool GlVideoSurface::attachPending() const { return m_impl->attachPending(); }

void GlVideoSurface::detach() { m_impl->detach(); }

void GlVideoSurface::resizeSurface(const QSize &devicePx) { m_impl->setViewportSize(devicePx); }

bool GlVideoSurface::eventFilter(QObject *watched, QEvent *event) {
    if (watched == this || watched == window()) {
        switch (event->type()) {
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::WindowStateChange:
            m_impl->updateHiddenState();
            break;
        default:
            break;
        }
    }
    return VideoSurface::eventFilter(watched, event);
}

void GlVideoSurface::handleContextLost(QOpenGLContext *lostContext) {
    OXBOW_LOG_WARNING() << "OpenGL context lost; video rendering stopped until restart";
    m_impl->releaseResourcesIfContext(lostContext);
}
