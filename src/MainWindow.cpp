#include "pch.h"

#include "MainWindow.h"

#include "ActionManager.h"
#include "AppPaths.h"
#include "BookmarkManager.h"
#include "Constants.h"
#include "CustomToolManager.h"
#include "ExternalTool.h" // N142：MediaInfo 条目的 ini 键名单点
#include "HttpClient.h"
#include "Logging.h"
#include "MediaInfoHelper.h"
#include "ServiceRegistry.h"
#include "TraversalPolicy.h"
#include "UpdateChecker.h" // N151：检查更新后端（主窗子对象）
#include "Util.h"
#include "ai/AiSubtitleCatalog.h" // N146：复核原因文案
#include "ai/AiSubtitleJob.h"     // N146：任务归主窗持有
#include "mpvbridge/MpvApiPort.h"
#include "mpvbridge/MpvController.h"
#include "mpvbridge/MpvKeyName.h"        // N87：未认领按键的 mpv 键名翻译
#include "mpvbridge/ScriptMessageBus.h"  // N174：脚本客户端消息总线装配
#include "mpvbridge/ScriptVersionHost.h" // N174：版本协议宿主装配
#include "platform/FrameBackend.h"
#include "platform/FrameBackendFactory.h"
#include "platform/PlatformUtil.h"
#include "playbackreport/PlaybackReportDriver.h"     // N74：上报驱动器装配与退出序
#include "playbackreport/PlaybackReporterRegistry.h" // N74：报告者注册表 provide 与判据现查
#include "playbackreport/ReporterSwitchCatalog.h"    // N99：上报开关账目（登记与聚合单点）
#include "playlist/Playlist.h"         // N57 §2.6：经 PlaylistWidget::listOf 取身份，需完整类型
#include "playlist/PlaylistRegistry.h" // N57 §2.3：装配顶点创建列表注册表（默认名与保留身份的出处）
#include "playlist/PlaylistWidget.h"
#include "playlist/ScriptListChannel.h" // N179：脚本列表通道装配与 provide
#include "playlist/ScriptListHost.h"    // N179：script-playlist 协议宿主装配
#include "providers/ProviderCatalog.h"  // N181：默认 tab 的静态提供者经静态工厂出生，只此一处调用
#include "singleinstance/InstanceChannel.h"
#include "streams/StreamRelay.h"
#include "streams/StreamTransit.h" // N55 §2.7：书签存储串的转接形态分岔（判据与 §3.6 同一条）
#include "thumb/ThumbSessionCoordinator.h" // N107：缩略图会话与停机收口
#include "ui/AboutDialog.h"
#include "ui/AiSubtitleDialog.h" // N146：AI 字幕生成对话框（按需创建，视图侧收步骤与进度）
#include "ui/ScriptActionHost.h" // N173：script-action 协议宿主装配
#include "ui/ScriptActionSpec.h" // N173：@id 绑定识别与动作查表
#include "ui/ScriptMenuHost.h"   // N172：脚本上下文菜单宿主装配
#include "ui/VideoSurface.h"
#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
#include "installer/DependencyInstallJob.h" // N150：安装作业（主窗持有）
#include "ui/DependencyInstallerWizard.h"   // N150：安装向导（按需创建）
#endif
#ifdef OXBOW_WINTRACE
#include "windowtrace/WindowTrace.h" // N193：记录器装配入口（仅 ON 构建可见）
#endif
#include "ui/BookmarkEditorDialog.h"
#include "ui/CacheStatusOsd.h" // N153：缓冲状态 OSD
#include "ui/ChapterSlider.h"
#include "ui/CustomToolListDialog.h"
#include "ui/FilterListWidget.h"
#include "ui/FrameMetrics.h"     // N156 / N219：窗框几何换算与手势判定（纯函数单源）
#include "ui/MpvBindingDialog.h" // N89：mpv 键位编辑（input.conf）
#include "ui/NavigatorPanel.h"
#include "ui/OpenUrlDialog.h" // N131
#include "ui/OsdController.h" // N113：三形态 OSD 控制器
#include "ui/SettingsDialog.h"
#include "ui/ShortcutsDialog.h" // N86
#include "ui/SubtitleBrowserDialog.h"
#include "ui/ThemedIconEngine.h"
#include "ui/ThumbWindow.h"    // N107：缩略图宿主窗
#include "ui/UpdateDialog.h"   // N151：检查更新对话框（按需创建）
#include "ui/WindowTitleBar.h" // N156：主窗自绘标题栏

namespace {

// N162：视频几何合并落位事件（registerEventType 只动原子计数，静态期可用）
const QEvent::Type kVideoGeometrySyncEvent = static_cast<QEvent::Type>(QEvent::registerEventType());

// ——文件级调档值——唯一使用点均在本文件，故不入 Constants.h（那里只放跨文件共享的
// 全局常量与默认清单）。集中置顶：调档只动这一处

// 镜像回灌冷却（毫秒）：mpv 属性变更事件不带来源，自写回灌与外部快输入在事件面同形，
// 只能按时间窗截断——一次被接受的形态切换起，此窗口内到达的镜像回灌一律按真相吸收。
// 取值须大于回灌延迟；用户请求不在此窗内被拒（走计划的代次替换）
constexpr int kPlacementCooldownMs = 100;

// N67 视频区光标自动隐藏：播放中光标停在视频区且持续该时长无鼠标活动即隐藏
// （Qt::BlankCursor）；任何鼠标活动立即恢复并重新计时
constexpr int kCursorAutoHideMs = 3000;

// ——N156 窗口几何常量——
// N66 全屏浮窗：右缘唤出播放列表浮窗的触发带宽（本轮第三条顶边触发区同用此值）
// 与左缘拖宽热区宽度
constexpr int kFullscreenEdgeTriggerWidth = 16;
constexpr int kFullscreenResizeHotspotWidth = 6;

// 播放列表展开宽度默认值（客户区像素，A20）：展开时主窗口向右扩展该宽度；用户拖动过
// splitter 把手则用进程内记忆宽度。实测 win11 下 336 宽度正好可以让 16:9 的视频在
// 最大化时播放区无黑边
constexpr int kPlaylistDefaultWidth = 336;
// 视频区默认尺寸（A20）：启动时视频区恰好为此尺寸；同时作为视频区最小尺寸下限
// （占位符最小尺寸取此值，也是空间不足时压缩视频区的下限）。
// 宽度 480 为实测下限——再窄底部控制栏即显示不全，勿再下调
constexpr QSize kVideoDefaultSize(480, 320);

// N110 画面比例内建档：比值档常量表——value 与 mpv 对同一写法的解析同源（C 双
// 精度直除，double 可精确比），勾选比对只认 double（读回串是归一化十进制，串
// 比较完全不可用，含"no"在内）。N123：档名与写入 token 都归 ActionManager，本表
// 只承担业务数值与身份，不复制文案。档间最小间距 |16/9 − 1.85| = 0.0722，勾选
// 容差 0.01 远小于其半，至多命中一档
struct AspectPreset {
    ActionManager::Id id;
    double value;
};
constexpr AspectPreset kAspectPresets[] = {
    {ActionManager::Id::Aspect4x3, 4.0 / 3.0},     {ActionManager::Id::Aspect16x9, 16.0 / 9.0},
    {ActionManager::Id::Aspect16x10, 16.0 / 10.0}, {ActionManager::Id::Aspect1_85, 1.85},
    {ActionManager::Id::Aspect2_35, 2.35},
};

// N123：窗口尺寸倍率档——Id 与倍率，供连接与启用态刷新；菜单文案与注释归登记表，
// 此处不复制 token
struct WindowScale {
    ActionManager::Id id;
    double factor;
};
constexpr WindowScale kWindowScales[] = {
    {ActionManager::Id::WindowSize0_25x, 0.25}, {ActionManager::Id::WindowSize0_5x, 0.5},
    {ActionManager::Id::WindowSize1x, 1.0},     {ActionManager::Id::WindowSize1_5x, 1.5},
    {ActionManager::Id::WindowSize2x, 2.0},
};

// N119：菜单描述表在 ui/MenuSpec.h（唯一来源）；本文件只做渲染与两个入口

// 进度条悬停 tooltip 合并节流：悬停 move 按鼠标事件率到达，而 tooltip 文本逐像素
// 就变（hh:mm:ss 只到秒，长片源 1px ≈ 数秒），Qt 的"文本未变即复用"形同虚设——
// 逐事件直发时每次都在重排 + 重定位顶层 tooltip 窗，实测悬停即吃满单核（注释掉
// showText 立即回落）。窗口内的多条 move 只按最后一条位置算一次
constexpr int kSeekTipCoalesceMs = 30;

// 字幕浏览器要的取数许可与版本对，从现读在播条目得出（条目由 livePlayingEntity 现读，
// mpv 先更新 playlist-pos 再装载新文件，track-list 推送到达时行号已就位）。
// 许可判据就用 supportsSecondaryDecode 这一条白名单——它说的正是"允许在播放之外另起
// 一路解码"，缩略图与字幕取数同源，不另设位。认不出条目按不可取处理，是安全缺省：
// 宁可回绝一条本可取的本地片，也不放行一条要整片扫描的网络来源——转接串本身不认来源，
// WebDAV / Jellyfin 与 crypt 的 oxbow:// 在取数模块侧同形，这一位因此是唯一的门。
// 版本对取实体 fileMeta 的 modified / size——crypt 由提供者枚举期注入（size = 明文长度、
// mtime = 密文文件 mtime），读的是已注入缓存；本地实体首次读触发单次 stat。
// 条目必先自证它就是要的那一条：信号载荷是事件当时的那条串，现读行号说的是"此刻"，
// GUI 被占住期间 mpv 已换行即错配（N104 的"宁漏不串"在此同形）——判据用键级 matches，
// 形态漂移认得出同一条内容，认错条目则连许可带版本对一并回落默认值。
// 仅本文件两个调用点使用，不入头文件
SubtitleRequestContext subtitleRequestContext(const PlaylistEntity::Ptr &entity,
                                              const QString &mediaPath) {
    SubtitleRequestContext ctx;
    if (!entity || !entity->matches(StreamTransit::unwrap(mediaPath)))
        return ctx;
    ctx.access = entity->supportsSecondaryDecode() ? SubtitleSourceAccess::Fetchable
                                                   : SubtitleSourceAccess::NotFetchable;
    const FileMeta &meta = entity->fileMeta();
    if (meta.modified)
        ctx.version.mtimeSecs = meta.modified->toSecsSinceEpoch();
    if (meta.size)
        ctx.version.bytes = *meta.size;
    return ctx;
}

} // namespace

// N15：章节+书签数据与合并规则的唯一持有者（MainWindow.cpp 文件内实现，
// 头文件仅前向声明）。职责：接收原始章节 → 内部严格 == 去重 + time 升序；
// 对外提供三视图——去重章节（菜单段/标记基数）、原始章节（全量）、
// 原始书签（书签按冻结口径永不查重，BookmarkManager 即原始源，此处为
// 统一读入口）。三处消费者（滑条标记 / tooltip 命中 / 章节菜单勾选）共用
// 同一合并规则。缓存键仅剩脏标志：章节/书签/文件切换均为低频信号，全部
// 经 setChapters/invalidate 置脏，身份与 key 只在脏时惰性同步查询一次——
// 命中路径零 IPC
class MarkAggregator {
  public:
    struct Mark {
        double time = 0.0;
        QString title;
        bool isBookmark = false;
        BookmarkManager::Origin origin; // N77：书签条目逐组随条（章节条目为空 Origin）
    };

    explicit MarkAggregator(BookmarkManager *bookmarks) : m_bookmarks(bookmarks) {}

    // 章节数据：接收原始（不去重），内部严格 == 去重（保留首项）+ time 升序。
    // 传空即清空（文件切换/停止）。去重规则与合并规则同处收口
    void setChapters(const QList<MpvController::ChapterInfo> &raw) {
        m_rawChapters = raw;
        m_chapters.clear();
        for (const auto &c : raw) {
            bool dup = false;
            for (const auto &d : m_chapters)
                if (d.time == c.time) {
                    dup = true;
                    break;
                }
            if (!dup)
                m_chapters.append(c);
        }
        std::stable_sort(m_chapters.begin(), m_chapters.end(),
                         [](const MpvController::ChapterInfo &a,
                            const MpvController::ChapterInfo &b) { return a.time < b.time; });
        m_dirty = true;
    }

    // 去重排序后的章节（菜单章节段 / 合并标记基数）
    const QList<MpvController::ChapterInfo> &chapters() const { return m_chapters; }
    // 原始章节（原样不去重；需要全量时用）
    const QList<MpvController::ChapterInfo> &rawChapters() const { return m_rawChapters; }
    // N77 §2.3：书签读入口统一收 (uuid, key)，内部按豁免分派——本地内容按 key 合并
    // 同键全部组（逐组条目带各自来源，按组序拼接），远端严格按 (uuid, key) 单组读。
    // 返回 Mark 形态（isBookmark 恒真），菜单陈列 / 自动取号 / 合并标记共用同一分派
    // 结果；空 key（无正播）返回空
    QList<Mark> bookmarks(const QUuid &listUuid, const QString &key) const {
        QList<Mark> out;
        if (key.isEmpty() || !m_bookmarks)
            return out;
        auto push = [&out](const BookmarkManager::Origin &origin,
                           const QList<BookmarkManager::Bookmark> &list) {
            for (const auto &b : list)
                out.append({b.time, b.title, true, origin});
        };
        if (m_bookmarks->allGroupsLocal(key)) {
            for (const auto &ge : m_bookmarks->groupsByKey(key))
                push(ge.origin, ge.bookmarks);
        } else {
            push(m_bookmarks->bookmarkOrigin({listUuid, key}),
                 m_bookmarks->bookmarks({listUuid, key}));
        }
        // 合并视图按组序拼接后在消费侧补一次时间序：groupsByKey 的组序是记账口径，
        // 单组本按 time 有序，跨组拼接不再保证全局有序（改前单组恒有序，菜单直接
        // 消费本查询，乱序即回归）；稳定序保持同刻条目的组内相对次序
        std::stable_sort(out.begin(), out.end(),
                         [](const Mark &a, const Mark &b) { return a.time < b.time; });
        return out;
    }
    // 书签/装载完成等任意内容变更后调用
    void invalidate() { m_dirty = true; }

    // 合并清单：当前文件的章节 ∪ 书签，time 升序；同 time（严格 ==）书签覆盖章节。
    // 返回内部缓存 const 引用（零拷贝）；引用仅在下次 marks()/invalidate 前有效，
    // 调用方须即时消费，不得跨变更持有。
    // N56 §2.7：书签查表键取自调用方给的正播实体（空指针即无正播，书签段为空），
    // 本类不再读 mpv 属性——凡"以当前内容为对象"的读点统一归正播实体。
    // N77 §2.3：签名收 (uuid, key)，书签段经豁免分派（本地合并读、远端严格读）
    const QList<Mark> &marks(const QUuid &listUuid, const QString &key) const {
        if (!m_dirty)
            return m_cache;
        QList<Mark> out;
        for (const auto &c : m_chapters)
            out.append({c.time, c.title, false, BookmarkManager::Origin()});
        if (!key.isEmpty() && m_bookmarks) {
            for (const Mark &m : bookmarks(listUuid, key))
                out.append(m);
        }
        std::stable_sort(out.begin(), out.end(),
                         [](const Mark &a, const Mark &b) { return a.time < b.time; });
        QList<Mark> merged;
        for (const auto &m : out) {
            bool found = false;
            for (int i = 0; i < merged.size(); ++i) {
                if (merged[i].time == m.time) {
                    found = true;
                    if (m.isBookmark && !merged[i].isBookmark)
                        merged[i] = m;
                    break;
                }
            }
            if (!found)
                merged.append(m);
        }
        m_cache = merged;
        m_dirty = false;
        return m_cache;
    }

    // 命中：marks 中 time ≤ timePos 的最大项；无命中返回空
    std::optional<Mark> hit(double timePos, const QUuid &listUuid, const QString &key) const {
        const auto &list = marks(listUuid, key);
        std::optional<Mark> result;
        for (const auto &m : list) {
            if (m.time <= timePos)
                result = m;
            else
                break;
        }
        return result;
    }

  private:
    BookmarkManager *m_bookmarks;                    // 非拥有
    QList<MpvController::ChapterInfo> m_rawChapters; // 原始章节（setChapters 入参原样）
    QList<MpvController::ChapterInfo> m_chapters;    // 严格 == 去重 + time 升序
    mutable QList<Mark> m_cache;
    mutable bool m_dirty = true;
};

// N66 §三-4：弹层 / 模态对话框关闭观察器——app 级过滤的独立承载对象（文件内类，
// MarkAggregator 同款口径）。不用 MainWindow 自身挂 qApp 过滤：app 路径会把本类
// 对象的全部事件再送一遍 MainWindow::eventFilter，视频区 dblclick / 滚轮 / 按下等
// 分支被二次执行（实测：双击全屏连切两次、闪一下即回）。本类只做一件事：顶级弹层
// 或模态对话框关闭后补一次浮窗显隐重评；以主窗为 parent 随亡，父链保证析构期无
// 迟到回调
class PopupCloseWatch : public QObject {
  public:
    PopupCloseWatch(std::function<void()> onPopupClosed, QObject *parent)
        : QObject(parent), m_onPopupClosed(std::move(onPopupClosed)) {}

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        // Qt 无 ClosePopup 事件类型，以 Close / Hide 命中为准。观察面：顶级弹层
        // （Qt::Popup）+ 顶级对话框（QDialog——播放列表自带的列表设置 / 新建 /
        // 删除确认 / Notice / 加文件均为模态 exec，parent 在浮窗内，§二-9 的
        // "本轮全为非模态"前提对它们不成立，模态结束必须补重评）
        if (event->type() == QEvent::Hide || event->type() == QEvent::Close) {
            if (auto *w = qobject_cast<QWidget *>(watched);
                w && w->isWindow() && (w->windowType() == Qt::Popup || qobject_cast<QDialog *>(w)))
                QTimer::singleShot(0, this, m_onPopupClosed); // 完全关闭后再重评
        }
        return false;
    }

  private:
    std::function<void()> m_onPopupClosed;
};

// ---- N67：播放时视频区光标自动隐藏 ----
// 视频区光标行为机（文件内类，PopupCloseWatch 同款口径；唯一调用方是 MainWindow，
// 不另立文件）。播放中光标停在视频区 3 秒无鼠标活动即藏（Qt::BlankCursor），
// 任何活动立即恢复并重新计时；暂停 / 停止立即恢复。不区分全屏与否，但小窗模式
// 整体不布防。
// mpv 侧 cursor-autohide 不参与本行为：N119 起入口全平台显式置 no——核心侧的自动隐藏
// 不需要鼠标事件做前提就会向 VO 预推"藏"，留着它等于把本类搭在上游实现的偶然上。
// 光标行为单源于本类（N67 §二-1）
class CursorAutoHider : public QObject {
  public:
    explicit CursorAutoHider(VideoSurface *video, QObject *parent)
        : QObject(parent), m_video(video) {
        m_timer.setSingleShot(true);
        m_timer.setInterval(kCursorAutoHideMs);
        connect(&m_timer, &QTimer::timeout, this, &CursorAutoHider::onTimeout);
        bindVideo(video);
    }

    void setVideoSurface(VideoSurface *video) {
        if (m_video == video)
            return;
        showCursor();
        m_timer.stop();
        unbindVideo();
        m_video = video;
        bindVideo(video);
        updateState();
    }

    // 播放态喂入（MpvController::pauseChanged / idleActive 转发）。两属性观察均
    // 在 observe 后立即推送一次当前值，接线完成即有正确初态；即便初值未达，
    // 默认即"非播放"，漏布防只会晚藏、绝不误藏
    void setPaused(bool paused) {
        if (m_paused == paused)
            return;
        m_paused = paused;
        updateState();
    }
    void setIdle(bool idle) {
        if (m_idle == idle)
            return;
        m_idle = idle;
        updateState();
    }
    // 小窗模式喂入：小窗内视频区就是整个窗口，指针是唯一的操作凭据
    void setMini(bool mini) {
        if (m_mini == mini)
            return;
        m_mini = mini;
        updateState();
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched != m_video)
            return false; // 只服务自己的安装点
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::Wheel:
            onActivity();
            break;
        default:
            break;
        }
        return false; // 一律放行：MainWindow 为 N66 装的过滤器与 widget 层继续收
    }

  private:
    void bindVideo(VideoSurface *video) {
        video->installEventFilter(this);
        connect(video, &VideoSurface::pointerMove, this, &CursorAutoHider::onActivity);
        connect(video, &VideoSurface::pointerLeave, this, [this] {
            // Leave 瞬间坐标可能仍在边界内，不走 updateState 以免误重布防
            showCursor();
            m_timer.stop();
        });
    }

    void unbindVideo() {
        if (!m_video)
            return;
        m_video->removeEventFilter(this);
        disconnect(m_video, nullptr, this, nullptr);
    }

    bool playing() const { return !m_paused && !m_idle; }

    bool cursorInVideo() const {
        return m_video->rect().contains(m_video->mapFromGlobal(QCursor::pos()));
    }

    // 收口：活动驱动与状态驱动同一套判定。非播放 → 恢复显示 + 停表；播放且光标
    // 在区内 → 布防（start 即从头计满时长）。隐藏只发生在到期复核通过的那一次
    void updateState() {
        showCursor();
        if (!m_mini && playing() && m_video->isVisible() && cursorInVideo())
            m_timer.start();
        else
            m_timer.stop();
    }

    void onActivity() { updateState(); }

    // 到期四条件复核（N67 §二-5）：任一不过只停表不动作，不自动续期、不轮询
    void onTimeout() {
        if (m_mini || !playing() || !m_video->isVisible() || QApplication::activePopupWidget() ||
            !cursorInVideo())
            return;
        m_video->setCursor(Qt::BlankCursor);
        m_hidden = true;
    }

    void showCursor() {
        if (!m_hidden)
            return;
        m_hidden = false;
        m_video->unsetCursor();
    }

    QTimer m_timer;
    VideoSurface *m_video;
    bool m_paused = true; // 初值即"暂停"：接线后由属性观察初值推送校正
    bool m_idle = true;
    bool m_mini = false; // 小窗期不布防，初值即"非小窗"（启动不进小窗）
    bool m_hidden = false;
};

// N156：子控件边缘的缩放热区与光标。视频区 / 列表 / 控制行铺满客户区，容器边距
// 只剩 1px，鼠标落在子控件上时容器收不到边缘事件——这里在 qApp 层补上：鼠标进入
// 主窗任意子控件的边缘 4px 就把光标设到该控件，按下交 dispatchGesture。Windows 的
// 边缘已被系统命中测试接管（Qt 收不到），本过滤器自然只在 Linux 这类无原生手势
// 通道的形态实际生效。
class MainWindow::EdgeGestureWatch : public QObject {
  public:
    explicit EdgeGestureWatch(MainWindow *main) : QObject(main), m_main(main) {
        qApp->installEventFilter(this);
    }
    ~EdgeGestureWatch() override {
        if (QCoreApplication::instance())
            QCoreApplication::instance()->removeEventFilter(this);
    }

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        const QEvent::Type type = event->type();
        if (type != QEvent::MouseMove && type != QEvent::MouseButtonPress &&
            type != QEvent::MouseButtonRelease && type != QEvent::Leave)
            return false;
        auto *w = qobject_cast<QWidget *>(watched);
        if (!w || w == m_main || w->window() != m_main)
            return false;
        const auto *me = static_cast<QMouseEvent *>(event);
        // 自驱动 Resize 环路的推进与收口。Begin 多发生在子控件上（标题栏顶带、
        // 底部按钮行、视频区边缘），按下被本过滤器吞掉后 Qt 不建立隐式 grab、
        // 事件续流断裂（非追踪子控件收不到 move，环路挂死），故起步即 grabMouse
        // 接管，Update / End 一并在本过滤器转发收口
        if (m_grabWidget) {
            if (type == QEvent::MouseMove) {
                m_main->dispatchGesture(GesturePhase::Update, GestureKind::Resize,
                                        m_main->m_gestureEdges, me->globalPosition().toPoint());
                return true;
            }
            if (type == QEvent::MouseButtonRelease) {
                if (m_main->m_gestureMode == GestureMode::Resize)
                    m_main->dispatchGesture(GesturePhase::End, GestureKind::Resize, {}, {});
                resetCursor();
                m_grabWidget->releaseMouse();
                m_grabWidget.clear();
                return true;
            }
            return false;
        }
        if (type == QEvent::Leave) {
            resetCursor();
            return false;
        }
        // 铺满屏面的形态无热区（边距全 0），事件原样放行——否则边缘按下被空吞、子控件
        // 点击丢失。小窗保留热区（原生 Wayland 边缘缩放、xcb 自驱动保比靠它）
        if (fillsScreen(m_main->placement())) {
            resetCursor();
            return false;
        }
        // 装饰归系统的形态由系统接管边缘缩放，热区在此吞下按下会让原生手势收不到
        // 事件；迷你壳仍走热区与自驱动环路（N139）
        if (m_main->m_frameBackend->systemOwnsChrome()) {
            resetCursor();
            return false;
        }
        const Qt::Edges edges = FrameMetrics::hotZoneEdges(
            m_main->size(), m_main->mapFromGlobal(me->globalPosition().toPoint()));
        if (!edges) {
            resetCursor();
            return false;
        }
        applyCursor(w, edges);
        if (type == QEvent::MouseButtonPress && me->button() == Qt::LeftButton) {
            m_main->dispatchGesture(GesturePhase::Begin, GestureKind::Resize, edges,
                                    me->globalPosition().toPoint());
            // Native 后端进系统模态循环（m_gestureMode 不置位），不接管事件流
            if (m_main->m_gestureMode == GestureMode::Resize) {
                w->grabMouse();
                m_grabWidget = w;
            }
            return true;
        }
        return false;
    }

  private:
    void applyCursor(QWidget *w, Qt::Edges edges) {
        if (m_cursorOwner != w) {
            resetCursor();
            m_cursorOwner = w;
        }
        if (!(edges & (Qt::LeftEdge | Qt::RightEdge)))
            w->setCursor(Qt::SizeVerCursor);
        else if (!(edges & (Qt::TopEdge | Qt::BottomEdge)))
            w->setCursor(Qt::SizeHorCursor);
        else if ((edges & (Qt::LeftEdge | Qt::TopEdge)) == (Qt::LeftEdge | Qt::TopEdge) ||
                 (edges & (Qt::RightEdge | Qt::BottomEdge)) == (Qt::RightEdge | Qt::BottomEdge))
            w->setCursor(Qt::SizeFDiagCursor);
        else
            w->setCursor(Qt::SizeBDiagCursor);
    }
    void resetCursor() {
        if (m_cursorOwner) {
            m_cursorOwner->unsetCursor();
            m_cursorOwner.clear();
        }
    }

    MainWindow *m_main;
    QPointer<QWidget> m_cursorOwner;
    QPointer<QWidget> m_grabWidget; // 自驱动环路起步时接管事件流的控件（Begin 所在子控件）
};

QWidget *MainWindow::videoWidget() const { return m_videoWidget; }

VideoSurface *MainWindow::videoSurface() const { return m_videoWidget; }

bool MainWindow::attachVideoSurface(mpv_handle *handle) {
    const WId nativeHandle = m_videoWidget->nativeHandle();
    return m_videoWidget->attach(handle, nativeHandle);
}

void MainWindow::bindVideoSurfacePointer(VideoSurface *surface) {
    connect(surface, &VideoSurface::pointerMove, this, &MainWindow::onVideoPointerMove);
    connect(surface, &VideoSurface::pointerLeave, this, &MainWindow::onVideoPointerLeave);
}

void MainWindow::onVideoPointerMove(const QPointF &pos) {
    if (mouseForwardingActive())
        forwardMouseMove(pos);
    // N66：全屏期唤起——原始 move 早于 widget 层追踪门闸
    if (fullscreen())
        evaluateOverlayVisibility(m_videoWidget->mapTo(this, pos.toPoint()));
}

void MainWindow::onVideoPointerLeave() {
    if (mouseForwardingActive())
        forwardMouseLeave();
}

// ---- N156：自绘窗框装配 ----
// 标题栏容器放中央容器首行、不进 QMainWindow 菜单区：样式或平台主题经 menuBar() 取菜单栏时，
// Qt 会自建 QMenuBar 顶掉菜单区里的非 QMenuBar 控件（子树一并 deleteLater）
//
// N139：菜单栏归系统时它是主窗的 QMenuBar、菜单区不留占位；归本窗时嵌在标题带容器里、
// 菜单区只留隐藏占位
void MainWindow::assembleChromeWidgets() {
    m_centralFrame = new QWidget(this);
    auto *centralLayout = new QVBoxLayout(m_centralFrame);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    if (Platform::menuBarIsSystemOwned()) {
        // 标题栏归系统时自绘条只在迷你壳现身，是无框壳里唯一的退出入口，关闭钮退出小窗
        // 而非退出程序
        m_menuBar = new QMenuBar(this);
        setMenuBar(m_menuBar);
        m_titleBar = new WindowTitleBar(this, m_centralFrame);
        m_titleBar->setMode(WindowTitleBar::Mode::Mini);
        m_titleBar->hide();
        centralLayout->addWidget(m_titleBar);
    } else {
        m_titleBarContainer = new QWidget(m_centralFrame);
        auto *titleLayout = new QVBoxLayout(m_titleBarContainer);
        titleLayout->setContentsMargins(0, 0, 0, 0); // 边环统一由中央容器承担
        titleLayout->setSpacing(0);
        m_titleBar = new WindowTitleBar(this);
        titleLayout->addWidget(m_titleBar);
        m_menuBar = new QMenuBar(m_titleBarContainer);
        // KDE 样式（Breeze）的 WindowManager 把菜单栏空白处的按住拖动改发系统拖动，落点是它
        // 自己取的指针位置而非按下点，窗口会瞬移到指针左上角；本窗的拖动面只有标题带一个，
        // 用样式自己的退出属性让它不介入
        m_menuBar->setProperty("_kde_no_window_grab", true);
        titleLayout->addWidget(m_menuBar);
        centralLayout->addWidget(m_titleBarContainer);
        // 1px 边环与容器自身的未按下 move 都须开追踪才投递（qApp 层据此判热区光标）
        m_titleBarContainer->setMouseTracking(true);
        // 菜单区只留隐藏的空菜单栏占位，供样式 / 平台主题取用；此后不得再动菜单区
        QMenuBar *menuPlaceholder = new QMenuBar(this);
        setMenuBar(menuPlaceholder);
        menuPlaceholder->hide();
    }
    // splitter 内部装配与 A20 锚点不变
    centralLayout->addWidget(m_splitter);
    // 标题带按自身高度定尺，多余高度全归 splitter（同为零 stretch 时 QBoxLayout 会平分）
    centralLayout->setStretch(0, 0);
    centralLayout->setStretch(1, 1);
    setCentralWidget(m_centralFrame);
    m_centralFrame->setMouseTracking(true);
}

MainWindow::MainWindow(MpvController *controller, AppearanceManager *appearance,
                       Backend preferredBackend, std::shared_ptr<StreamRelay> relay,
                       QWidget *parent)
    : QMainWindow(parent), m_controller(controller), m_relay(std::move(relay)),
      m_appearance(appearance) {
    // N156：主窗 flags 构造期一次定死（先于 m_videoWidget 装配触发的 windowHandle()
    // 与任何 winId()），此后全仓任何路径不得对主窗 setWindowFlags（2.1 不变量 1）
    // N139：装饰归系统的平台只给类型标志，其余全无框自绘；此刻后端尚未出生，能力位取不到
    setWindowFlags(Platform::windowFrameIsSystemOwned() ? Qt::Window
                                                        : Qt::Window | Qt::FramelessWindowHint);
    setWindowTitle(App::name());

    m_actions = new ActionManager(this); // A15：先于任何容器构建
    // 启动装配期收口：菜单创建前把 ini 覆盖应用到键位
    applyShortcutOverrides();

    // N56 §2.7：装配顶点——registry 由本类创建并持有，relay 的 provide<StreamRelayIf>
    // 亦在此完成（硬顺序②：必须早于 PlaylistWidget 构造期出生的第一个提供者）。
    // HttpClient / TraversalPolicy 的注册同样归本类（自 PlaylistWidget 上移）
    m_registry = std::make_shared<ServiceRegistry>();
    if (m_relay)
        m_registry->provide<StreamRelayIf>(m_relay);
    provideHttpServices();
    provideTraversalPolicy();
    // N74：报告者注册表作为一个服务递送（显式注入、GUI 线程写 / 任意线程读、寿命
    // 随会话）。必须早于 PlaylistRegistry 与 PlaylistWidget 的构造——注册点在**列表
    // 绑定点**（Playlist 构造与换源两处，那里同时握着列表身份与提供者实例），句柄由
    // 本类经 PlaylistRegistry 下传给每个列表；取不到（测试自建 / 未装配）即不注册、
    // 不报错。提供者在构造期只造实例、不自注册（规格 §2）
    m_reporters = std::make_shared<PlaybackReporterRegistry>();
    m_registry->provide<PlaybackReporterRegistry>(m_reporters);
    // N151：检查更新后端——registry 建好即造（现取 HttpClient 的前提），主窗子对象，
    // 不入注册表
    m_updateChecker = new UpdateChecker(m_registry, this);
    // N74：驱动器对象——构造期出生、连好全部信号、不启动线程（按需启动见
    // maybeBootReportDriver；启动一次即不再销毁，进程生命周期存活、不 delete）。
    // 五条直连推送 AutoConnection：接收者已在工作线程 → queued 投递，与 GUI 侧同序；
    // 起播段那条经本类转发（要模型侧现算归属），另有两个 queued 调用由别处投
    // （setKeyEnabled / beginCollecting）。线程未起期间事件堆在其队列里，由折叠语义收敛
    m_reportDriver = new PlaybackReportDriver(m_controller, m_reporters);
    // 起播段经本类转发（不是直连）：来源列表身份只有模型知道——正播实体的归属，
    // 而播放串在直发形态下根本不带这个信息。连接顺序有讲究：本条必须早于下面
    // maybeBootReportDriver 那条，beginSegment 才先于 beginCollecting 入队
    connect(m_controller, &MpvController::fileLoaded, this, &MainWindow::forwardReportSegment);
    connect(m_controller, &MpvController::endFile, m_reportDriver,
            &PlaybackReportDriver::onEndFile);
    connect(m_controller, &MpvController::pauseChanged, m_reportDriver,
            &PlaybackReportDriver::onPauseChanged);
    connect(m_controller, &MpvController::idleActive, m_reportDriver,
            &PlaybackReportDriver::onIdleActive);
    connect(m_controller, &MpvController::mediaMetadataChanged, m_reportDriver,
            &PlaybackReportDriver::onMediaMetadataChanged);
    connect(m_controller, &MpvController::durationChanged, m_reportDriver,
            &PlaybackReportDriver::onDurationChanged);
    // 判据的唯一重查点（规格 §3）：起播即查，判据不成立则下一次起播自然补上
    connect(m_controller, &MpvController::fileLoaded, this, &MainWindow::maybeBootReportDriver);
    // 启动期 ini 初值经同一变更通路落表（queued；事件堆在 beginCollecting 之前，
    // 启动后按新表运作——陈旧表不得覆盖启动前的变更）
    syncReporterSwitches();
    // N57 §2.3：列表注册表同由装配顶点创建并持有——默认 tab 的静态提供者在此经
    // ProviderCatalog::createStaticProvider 造好交入（"谁调提供者工厂"只此一处），
    // 注册表只收成品、不认识服务注册表。
    // N74：另把报告者注册表过一道手给每个列表（注册点在 Playlist 一侧，那里有
    // 列表身份；本行已在 provide<PlaybackReporterRegistry> 之后）
    m_listRegistry = std::make_shared<PlaylistRegistry>(
        ProviderCatalog::createStaticProvider(m_registry), m_reporters);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->addWidget(createLeftArea());

    // 视频显示区域（N3）：主窗直接子控件，脱离布局管理，几何由
    // syncVideoGeometry 手动同步。父链构造期确定后全程不动——setParent 会
    // 销毁重建原生 HWND 使 mpv wid 失效。与后装配的窗框容器同为原生兄弟，
    // 后创建者默认压在本窗之上，故装配末须把视频区提到同级 Z 序顶端
    m_videoWidget = createVideoSurface(this, preferredBackend);
    m_videoWidget->installEventFilter(this); // 单击/双击、拖放、滚轮、右键菜单分流
    bindVideoSurfacePointer(m_videoWidget);  // 移动/离开由视频面按后端源层归口出流
    // N67：视频区光标自动隐藏——构造即接管事件过滤；播放态由 connectController
    // 的两条转发 connect 喂入
    m_cursorHider = new CursorAutoHider(m_videoWidget, this);

    // N113/N153：OSD 控制器须先于缩略图宿主创建
    m_osd = new OsdController(this, m_videoWidget, m_controller);
    m_cacheOsd = new CacheStatusOsd(this, m_videoWidget, m_controller);

    // N66 §三-4：弹层关闭补重评经 qApp 级过滤器观察——观察器为独立对象（原因见
    // PopupCloseWatch 类注释），主窗 eventFilter 只服务对象级过滤
    qApp->installEventFilter(new PopupCloseWatch([this] { reevaluateOverlays(); }, this));

    // 单击/双击区分定时器（N3）：间隔取系统双击间隔
    m_clickTimer = new QTimer(this);
    m_clickTimer->setSingleShot(true);
    connect(m_clickTimer, &QTimer::timeout, this, &MainWindow::onVideoClickTimeout);

    m_playlist = new PlaylistWidget(m_registry, m_listRegistry, m_splitter);
    m_playlist->attachController(m_controller); // N4：四步式停止前读取 time-pos
    m_splitter->addWidget(m_playlist);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);
    m_splitter->setCollapsible(0, false);
    // A20：禁止把手把播放列表拖到 0——显隐统一走专门入口（Ctrl+L/☰/菜单）并
    // 收口于 setPlaylistVisible；拖没列表会绕过收口导致勾选分叉且窗口宽度不收回，
    // 同时消除"记忆宽度可能为 0"的防御分支。不涉及 stretchFactor，
    // "窗口增量归左 pane"的既有语义不变
    m_splitter->setCollapsible(1, false);
    m_playlist->setVisible(false); // 播放列表默认隐藏
    // 拖动把手即时刷新列表宽记忆（拖动后直接收缩也记住正确宽度）；有待办即作废：用户分栏
    // 意图优先于上一次退场的恢复
    connect(m_splitter, &QSplitter::splitterMoved, this, [this] {
        notePlaylistSplit();
        m_paneRestore.reset();
    });
    m_playlist->loadPlaylists();

    m_bookmarkMgr = new BookmarkManager(App::paths().iniFile(), this);
    m_bookmarkMgr->load();

    // N134
    m_toolMgr = new CustomToolManager(App::paths().iniFile(), this);
    m_toolMgr->load();
    rebuildToolActions();       // N138：AM 键位已在此前 applyShortcutOverrides 落定
    rebuildControlBarButtons(); // N168：首帧前按默认视频宽兜底一次显隐

    m_marks = new MarkAggregator(m_bookmarkMgr); // N15：标记聚合器

    // N107：缩略图一侧全部交给协调器持有（引擎线程、宿主窗、会话机、停机握手）
    m_thumbs = new ThumbSessionCoordinator(m_progressSlider, this, m_videoWidget->backend(),
                                           m_relay, this);
    // 正常退出的异步收口点：协调器已隐藏宿主窗，Qt 循环只由 SHUTDOWN 出口收
    connect(m_thumbs, &ThumbSessionCoordinator::stopped, this, [] { QCoreApplication::exit(0); });

    // ---- N156 / N139：窗框装配 ----
    assembleChromeWidgets();

    // ---- N156：标题栏接线（mac 的自绘条只在迷你壳现身，接线与自绘平台同一套）----
    connect(m_titleBar, &WindowTitleBar::minimizeRequested, this, &QWidget::showMinimized);
    // 信号按当前态分流：Floating 态退出全屏（N88 镜像与勾选回写在函数内），
    // 否则最大化·还原；原生 NC 释放走同一函数（形态分流单源）
    connect(m_titleBar, &WindowTitleBar::maximizeRestoreRequested, this,
            &MainWindow::toggleMaximizeRestore);
    // 小窗关闭钮 = 退出小窗回 base（N68），其余形态关闭窗口
    connect(m_titleBar, &WindowTitleBar::closeRequested, this, [this] {
        if (mini())
            requestAlternatePlacement(WindowPlacement::Mini);
        else
            close();
    });
    connect(m_titleBar, &WindowTitleBar::menuRequested, this, [this](const QPoint &globalPos) {
        // 菜单栏隐藏时的菜单按钮出口：用 MenuSpec 渲染整张菜单（与右键菜单同源），
        // 弹层父指针显式挂主窗而非浮窗（pitfalls：transient parent 链）
        resetFocusBaseline();
        QMenu root(this);
        for (const MenuSpec::Group &group : MenuSpec::kGroups)
            renderMenuGroup(*root.addMenu(tr(group.title)), group);
        root.exec(globalPos);
    });
    connect(m_titleBar, &WindowTitleBar::dragMoveRequested, this, [this](const QPoint &gp) {
        dispatchGesture(GesturePhase::Begin, GestureKind::Move, {}, gp);
    });
    connect(m_titleBar, &WindowTitleBar::dragMoveUpdated, this, [this](const QPoint &gp) {
        dispatchGesture(GesturePhase::Update, GestureKind::Move, {}, gp);
    });
    connect(m_titleBar, &WindowTitleBar::dragMoveFinished, this,
            [this] { dispatchGesture(GesturePhase::End, GestureKind::Move, {}, {}); });
    connect(m_titleBar, &WindowTitleBar::systemMenuRequested, this,
            [this](const QPoint &globalPos) { m_frameBackend->showSystemMenu(globalPos); });
    // 同步直连：标题栏不反向依赖主窗
    connect(m_titleBar, &WindowTitleBar::focusResetRequested, this,
            &MainWindow::resetFocusBaseline);

    // N174：总线与版本宿主，先于任何业务宿主出生
    m_scriptBus = new ScriptMessageBus(controller, this);
    m_scriptVersion = new ScriptVersionHost(m_scriptBus, controller, this);

    // N173：script-action 宿主，actionsChanged 接简化刷新与按钮重建
    m_scriptActions = new ScriptActionHost(m_scriptBus, controller, this);
    connect(m_scriptActions, &ScriptActionHost::actionsChanged, this,
            &MainWindow::refreshToolActionStates);
    connect(m_scriptActions, &ScriptActionHost::actionsChanged, this,
            &MainWindow::rebuildControlBarButtons);

    // N172：脚本上下文菜单宿主，视频区已就绪（弹出与派发全归总线）
    m_scriptMenu = new ScriptMenuHost(m_scriptBus, controller, this, m_videoWidget);

    // N179：脚本列表通道与宿主须在总线出生之后装配（列表恢复更早，故提供者按需现取）。
    // 命令经注册表的跨线程端口下发；端口就是控制器自身，不另建转发层——控制器是主窗
    // 子对象，此处只登记非拥有句柄
    m_registry->provide<MpvApiPort>(std::shared_ptr<MpvApiPort>(controller, [](MpvApiPort *) {}));
    m_scriptListChannel =
        std::make_shared<ScriptListChannel>(m_registry, kScriptListReplyTimeoutMs);
    m_registry->provide<ScriptListChannel>(m_scriptListChannel);
    m_scriptList = new ScriptListHost(m_scriptBus, controller, m_scriptListChannel, this);

    // 后端先于连接装配：connectActions 与 restoreSettings 里的 applyFrame 都要读
    // supportsTopmost() 能力位；后端只依赖 this 与已就位的标题栏
    m_frameBackend = createFrameBackend(this, m_titleBar, this);

    // N119：连接先于装配——渲染只按描述表摆条目，不连任何信号
    connectActions();
    createMenuBar();
    connectController();

    // 导航器浮窗（N3 改按需创建）：冷启动不构造对象，首次打开经
    // ensureNavigator 创建；视口映射需要视频渲染区域的真实尺寸（黑边感知）

    // N10：启动固定默认尺寸；窗口几何/最大化状态不再持久化
    resize(960, 600);

    restoreSettings();
    applyFrame();
    // 两容器在视频区之后装配，Qt 把它们一并原生化；后创建的兄弟 HWND 默认压在
    // 视频 HWND 之上，黑色占位符随即盖住 mpv 输出。句柄终身稳定，装配末一次
    // 提到同级 Z 序顶端即可，运行期无需重排（N156）
    m_videoWidget->raise();
    new EdgeGestureWatch(this);
    updateChapterMenuState();
    updateChapterSlider();

    // N151：自动检查——启动后一次，运行期不再复查；结果只对"有新版本"弹窗
    QTimer::singleShot(3000, this, [this] { m_updateChecker->maybeCheckAutomatically(); });
    connect(m_updateChecker, &UpdateChecker::checkFinished, this,
            [this](UpdateChecker::Trigger trigger, UpdateChecker::Status status) {
                if (trigger == UpdateChecker::Trigger::Automatic &&
                    status == UpdateChecker::Status::UpdateAvailable)
                    showUpdateDialog(false); // 结果已就绪，不再发起检查
            });

#ifdef OXBOW_WINTRACE
    // N193：装配末尾唯一调用点。构造期窗口尚未 map，故记录器自己等首个 Show 才写 ready
    WindowTrace::attach(this, m_actions);
#endif
}

MainWindow::~MainWindow() {
    if (m_videoWidget)
        m_videoWidget->detach();
    Q_ASSERT(!m_thumbs || m_thumbs->engineStopped());
    // N179：脚本列表通道先关——注册表里的端口是控制器的非拥有句柄，关后不得再发送
    if (m_scriptListChannel)
        m_scriptListChannel->close();
    // 后端析构晚于本函数体，Host vtable 已切片；须提前摘过滤器，否则析构期原生消息
    // 经虚调用崩溃（0xC000041D）
    m_frameBackend->detach();
    // 未经 destroySubtitleBrowser 收口就退出时，在飞的 ffmpeg 由这里击杀
    if (m_subtitleExtractor)
        m_subtitleExtractor->cancel();
    // N146：对话框无父窗（任务栏落点），不随主窗销毁，这里兜底 delete（析构不发
    // finished，无双重 delete）；随后击杀在飞的 AI 生成链路（子进程、回环桥、
    // 工人线程与临时 wav 都在这一条收口里尽力清理）
    delete m_aiSubtitleDialog;
    m_aiSubtitleDialog = nullptr;
    if (m_aiSubtitleJob)
        m_aiSubtitleJob->cancel();
}

QWidget *MainWindow::createLeftArea() {
    auto *left = new QWidget;
    m_leftPane = left; // N66：重挂收口的挂回锚点
    auto *layout = new QVBoxLayout(left);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    // 第一行：视频区占位符（N3）——真实视频区已改为主窗直接子控件，
    // 此处仅提供布局槽位与几何锚点；黑色背景保证视觉不变，
    // 最小尺寸约束必须挂在受布局管理的占位符上（对手动的视频区无效）
    m_videoPlaceholder = new QWidget;
    // A20：最小尺寸按常量设置——默认尺寸即下限（480 为控制栏不裁切的实测下限，
    // 原值 480×270 的高度下限由 270 抬到 320）
    m_videoPlaceholder->setMinimumSize(kVideoDefaultSize);
    m_videoPlaceholder->setAutoFillBackground(true);
    QPalette pal = m_videoPlaceholder->palette();
    pal.setColor(QPalette::Window, Qt::black);
    m_videoPlaceholder->setPalette(pal);
    m_videoPlaceholder->installEventFilter(this); // Resize/Move → 合并落位请求
    layout->addWidget(m_videoPlaceholder, 1);

    // 第二行：进度条 + 音量条（行固定高度，音量条固定宽度）
    auto *seekRow = new QWidget;
    seekRow->setFixedHeight(28);
    auto *seekLayout = new QHBoxLayout(seekRow);
    seekLayout->setContentsMargins(8, 0, 8, 0);
    m_progressSlider = new ChapterSlider();
    m_progressSlider->setOrientation(Qt::Horizontal);
    m_progressSlider->setRange(0, 1000);
    // N8 Part3：未按下也接收 move，驱动 tooltip 跟随
    m_progressSlider->setMouseTracking(true);
    m_progressSlider->installEventFilter(this);
    // 悬停 tooltip 合并节流：move 只记最后位置，到期按该位置算一次
    // （逐事件直发的实测结论见 eventFilter 同名分支）
    m_seekTipTimer = new QTimer(this);
    m_seekTipTimer->setSingleShot(true);
    m_seekTipTimer->setInterval(kSeekTipCoalesceMs);
    connect(m_seekTipTimer, &QTimer::timeout, this, &MainWindow::flushSeekToolTip);
    // N8 Part5：停止态禁用且归零（起播经 playlistPosChanged 启用）
    m_progressSlider->setEnabled(false);
    m_progressSlider->setValue(0);
    m_volumeSlider = new QSlider(Qt::Horizontal);
    // R3：音量上限由 mpv 自管（volume-max 属性推送）；构造期用成员默认值 130
    // （与 mpv 默认一致），运行时经 applyVolumeMax(qRound) 同步。
    m_volumeSlider->setRange(0, m_volumeMax);
    m_volumeSlider->setValue(100);
    m_volumeSlider->setFixedWidth(100);
    m_volumeSlider->installEventFilter(this); // N5：滚轮调节走统一入口
    seekLayout->addWidget(m_progressSlider, 1);
    seekLayout->addSpacing(8);
    // N38：原 "Volume" 文本标签改图标按钮——点击切换静音，图标态经 mpv 推送驱动；
    // 与 Play 菜单静音项共用同一 QAction 实例（bindButton 统一接线）
    m_muteButton = new QToolButton;
    m_muteButton->setAutoRaise(true);
    m_muteButton->setFixedSize(24, 24);
    m_muteButton->setToolTip(tr("Mute"));
    m_muteAction = m_actions->action(ActionManager::Id::Mute);
    bindButton(m_muteButton, m_muteAction);
    applyMuteState(false); // 初值：未静音
    seekLayout->addWidget(m_muteButton);
    seekLayout->addWidget(m_volumeSlider);
    // N66：进度行与控制行不再直接进左 pane 布局，收进底部条带容器
    // m_bottomBar（spacing 取左 pane 布局原值 4，视觉零变化），
    // 占位符的 stretch 不变——容器是全屏期一次 setParent 的重挂单元
    m_bottomBar = new QWidget;
    auto *bottomLayout = new QVBoxLayout(m_bottomBar);
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    bottomLayout->setSpacing(4);
    bottomLayout->addWidget(seekRow);

    // 第三行：控制按钮行（自适应高度，按钮 36×36 由布局撑开，边框与按钮间距相等）
    auto *controlRow = new QWidget;
    auto *controlLayout = new QHBoxLayout(controlRow);
    controlLayout->setContentsMargins(8, 0, 8, 8);
    controlLayout->setSpacing(8);
    m_playButton = new QPushButton(QString());
    m_playButton->setToolTip(tr("Play/Pause"));
    m_playButton->setFixedSize(36, 36);
    m_stopButton = new QPushButton(QString());
    m_stopButton->setToolTip(tr("Stop"));
    m_stopButton->setFixedSize(36, 36);
    m_prevButton = new QPushButton(QString());
    m_prevButton->setToolTip(tr("Previous File"));
    m_prevButton->setFixedSize(36, 36);
    m_nextButton = new QPushButton(QString());
    m_nextButton->setToolTip(tr("Next File"));
    m_nextButton->setFixedSize(36, 36);
    m_timeLabel = new QLabel(QStringLiteral("00:00 / 00:00"));
    // N166：按两侧满 3 位小时的最宽形态量一次定宽；余量吸收渲染亚像素，不随字体 / 样式变化重算
    {
        constexpr int kTimeLabelSlackPx = 8;
        const QFontMetricsF fm(m_timeLabel->font());
        const int width = qCeil(fm.horizontalAdvance(QStringLiteral("999:59:59 / 999:59:59"))) +
                          kTimeLabelSlackPx;
        m_timeLabel->setFixedWidth(width);
    }
    m_trackButton = new QPushButton(QString());
    m_trackButton->setToolTip(tr("Select Track"));
    m_trackButton->setFixedSize(36, 36);
    m_trackButton->hide();
    m_settingsButton = new QPushButton(QString());
    m_settingsButton->setToolTip(tr("Settings"));
    m_settingsButton->setFixedSize(36, 36);
    m_playlistToggle = new QPushButton(QString());
    m_playlistToggle->setToolTip(tr("Show/Hide Playlist"));
    m_playlistToggle->setFixedSize(36, 36);
    m_playlistToggle->setCheckable(true);
    // 控制行图标钉 24：样式默认取 16，而这批素材的细笔画只有画幅的 1/12——摊到 16px
    // 不足一整像素，覆盖率封顶在约 0.7（实测峰值 alpha 180/255），观感就是"发灰"；
    // 笔画摊到 2 整像素才实心。音量行的静音钮在 24 的容器里保持默认尺寸，不入本组
    QPushButton *controlIcons[] = {m_playButton,  m_stopButton,     m_prevButton,    m_nextButton,
                                   m_trackButton, m_settingsButton, m_playlistToggle};
    for (QPushButton *b : controlIcons)
        b->setIconSize(QSize(24, 24));
    retintIcons(); // 控制行各钮与静音钮的图标初值——与主题切换后的重染同一个出口

    // 控制行按钮与音量行静音按钮不接受焦点（C2）：Space 归全局快捷键，
    // 避免焦点按钮被 Space 二次触发（N38：静音按钮并入本组）
    QAbstractButton *noFocusButtons[] = {m_playButton,     m_stopButton,  m_prevButton,
                                         m_nextButton,     m_trackButton, m_settingsButton,
                                         m_playlistToggle, m_muteButton};
    for (QAbstractButton *b : noFocusButtons) {
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QAbstractButton::pressed, this, &MainWindow::resetFocusBaseline);
    }

    // N38：进度条 / 音量条同样不接受焦点——同理把焦点留空，方向键恒为全局音量模式，
    // 滑条不被键盘单独驱动；滑条的按下信号名与按钮不同（sliderPressed），故另起一组
    QAbstractSlider *noFocusSliders[] = {m_progressSlider, m_volumeSlider};
    for (QAbstractSlider *s : noFocusSliders) {
        s->setFocusPolicy(Qt::NoFocus);
        connect(s, &QAbstractSlider::sliderPressed, this, &MainWindow::resetFocusBaseline);
    }

    controlLayout->addWidget(m_playButton);
    controlLayout->addWidget(m_stopButton);
    controlLayout->addWidget(m_prevButton);
    controlLayout->addWidget(m_nextButton);
    controlLayout->addSpacing(8);
    controlLayout->addWidget(m_timeLabel);
    // N168：左组紧随时间标签，右组顶在轨道钮之前
    m_leftToolBar = new ControlBarToolBox;
    m_rightToolBar = new ControlBarToolBox;
    controlLayout->addWidget(m_leftToolBar);
    controlLayout->addStretch(1);
    controlLayout->addWidget(m_rightToolBar);
    controlLayout->addWidget(m_trackButton);
    controlLayout->addWidget(m_settingsButton);
    controlLayout->addWidget(m_playlistToggle);
    // N168：两基准一次算定，此后不随布局变化。304 是零按钮且轨道钮隐藏时控制行除
    // 标签外的最小宽（边距、四钮、加隔、设置与列表钮及八道间距之和）；标签宽经
    // N166 setFixedWidth 落在 minimumWidth 上，构造期读它而非 crect
    m_controlSlotStride = 36 + controlLayout->spacing();
    m_controlBaseMinWidth = m_timeLabel->minimumWidth() + 304;
    bottomLayout->addWidget(controlRow);
    layout->addWidget(m_bottomBar); // 左 pane 布局末项（N66 容器）

    // A15：全局按钮统一经 bindButton 引用主实例（事件来源 trigger + 启停跟随）
    bindButton(m_playButton, m_actions->action(ActionManager::Id::PlayPause));
    bindButton(m_stopButton, m_actions->action(ActionManager::Id::Stop));
    bindButton(m_prevButton, m_actions->action(ActionManager::Id::PrevFile));
    bindButton(m_nextButton, m_actions->action(ActionManager::Id::NextFile));
    bindButton(m_settingsButton, m_actions->action(ActionManager::Id::Settings));
    connect(m_playlistToggle, &QPushButton::toggled, this, [this](bool on) {
        if (m_playlistAction)
            m_playlistAction->setChecked(on); // 经 QAction 统一到 setPlaylistVisible
        else
            setPlaylistVisible(on);
    });
    connect(m_trackButton, &QPushButton::clicked, this, &MainWindow::showTrackMenu);

    connect(m_progressSlider, &QSlider::sliderPressed, this, [this] { m_seeking = true; });
    connect(m_progressSlider, &QSlider::sliderReleased, this, &MainWindow::seekReleased);
    // N66 §三-4：滑条松手后按光标位置重评浮窗显隐（挂起条件解除；窗口态直通空操作）
    connect(m_progressSlider, &QSlider::sliderReleased, this, &MainWindow::reevaluateOverlays);
    connect(m_volumeSlider, &QSlider::sliderReleased, this, &MainWindow::reevaluateOverlays);
    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int value) {
        applyVolume(
            value); // B14：用户手势统一入口（拖动/点击；回流回写被 QSignalBlocker 拦截不入此）
        // 拖动 tooltip 与 OSD 同值同刻：挂 valueChanged 取的是滑条已消化的新值
        // （eventFilter 的 MouseMove 先于滑条处理事件，彼处读 value() 只能拿到
        // 上一次的值）；回流回写被 QSignalBlocker 拦截，不会从这里冒出 tooltip
        if (m_volumeSlider->isSliderDown())
            QToolTip::showText(QCursor::pos(), QStringLiteral("%1%").arg(value), m_volumeSlider);
    });

    return left;
}

// A15：无状态按钮统一接线。注意 trigger() 是编程式激活、绕过 enabled 检查
// （只有菜单点击/快捷键分发尊重禁用态），故必须同步 enabledChanged 让按钮
// 随 action 置灰，用户路径才能真正被拦住
void MainWindow::bindButton(QAbstractButton *btn, QAction *action) {
    connect(btn, &QAbstractButton::clicked, action, &QAction::trigger);
    connect(action, &QAction::enabledChanged, btn, &QWidget::setEnabled);
    btn->setEnabled(action->isEnabled());
}

// N119：动作连接唯一出生处，启动调一次——容器渲染永不连接，反复展开菜单因此不叠加
// 连接。结构归描述表与 createMenuBar，连接归本函数
void MainWindow::connectActions() {
    using AM = ActionManager;
    auto act = [this](AM::Id id) { return m_actions->action(id); };

    connect(act(AM::Id::Open), &QAction::triggered, this, &MainWindow::openFiles);
    connect(act(AM::Id::OpenUrl), &QAction::triggered, this, &MainWindow::openUrls);
    connect(act(AM::Id::Settings), &QAction::triggered, this, &MainWindow::ensureSettingsDialog);
    connect(act(AM::Id::Shortcuts), &QAction::triggered, this, &MainWindow::ensureShortcutsDialog);
    // N89：mpv 键位编辑器与 N86 并列相邻但完全独立——一个管 mpv 侧（input.conf），
    // 一个管插件侧（[shortcuts] 节）。登记在表里只为与其他菜单入口同处一处（默认不
    // 绑键、可改绑、禁用态处处生效），配置与键位仍互不共享
    connect(act(AM::Id::MpvKeyBindings), &QAction::triggered, this,
            &MainWindow::ensureMpvBindingDialog);
    // N134：工具列表编辑入口
    connect(act(AM::Id::CustomizeTools), &QAction::triggered, this, &MainWindow::customizeTools);
    // N78：截图组
    connect(act(AM::Id::ScreenshotCopy), &QAction::triggered, this,
            &MainWindow::copyScreenshotToClipboard);
    connect(act(AM::Id::ScreenshotSave), &QAction::triggered, this,
            &MainWindow::saveScreenshotToFile);
    connect(act(AM::Id::Quit), &QAction::triggered, this, &QWidget::close);

    connect(act(AM::Id::PlayPause), &QAction::triggered, this, &MainWindow::togglePause);
    connect(act(AM::Id::Stop), &QAction::triggered, this, &MainWindow::stop);
    connect(act(AM::Id::PrevFile), &QAction::triggered, this, &MainWindow::playlistPrev);
    connect(act(AM::Id::NextFile), &QAction::triggered, this, &MainWindow::playlistNext);
    // N5：音量步进（动作快捷键 ↑/↓ 全局生效，菜单为可见入口）
    connect(act(AM::Id::VolumeUp), &QAction::triggered, this,
            [this] { changeVolume(m_volumeKeyStep); });
    connect(act(AM::Id::VolumeDown), &QAction::triggered, this,
            [this] { changeVolume(-m_volumeKeyStep); });
    // N38：静音——命令取 mpv 实时属性读改写（勾选态只作显示，不参与判定）；
    // OSD 与 B14 音量同构：用户动作路径直显，不入 #1/#2/#3 合并队列
    m_muteAction = act(AM::Id::Mute);
    connect(m_muteAction, &QAction::triggered, this, [this] {
        const bool target = !m_controller->propertyFlag(QStringLiteral("mute"), false);
        m_controller->setProperty(QStringLiteral("mute"), target);
        m_osd->show(target ? tr("Mute: On") : tr("Mute: Off"));
    });
    // N6：速度控制组
    connect(act(AM::Id::SpeedUp), &QAction::triggered, this, [this] { changeSpeed(+0.25); });
    connect(act(AM::Id::SpeedDown), &QAction::triggered, this, [this] { changeSpeed(-0.25); });
    connect(act(AM::Id::SpeedReset), &QAction::triggered, this, &MainWindow::resetSpeed);
    // N15：章节与书签入口（菜单落点在章节段的动态填充里）
    connect(act(AM::Id::AddBookmark), &QAction::triggered, this, &MainWindow::onAddBookmark);
    connect(act(AM::Id::BookmarkEditor), &QAction::triggered, this,
            &MainWindow::ensureBookmarkEditor);

    m_playlistAction = act(AM::Id::Playlist);
    connect(m_playlistAction, &QAction::toggled, this, &MainWindow::setPlaylistVisible);

    m_navigatorAction = act(AM::Id::Navigator);
    connect(m_navigatorAction, &QAction::toggled, this, &MainWindow::setNavigatorVisible);

    // N146：AI 字幕生成对话框入口（非模态单例，按需创建）
    connect(act(AM::Id::GenerateSubtitle), &QAction::triggered, this,
            &MainWindow::ensureAiSubtitleDialog);
    // 当前文件行无任务时随在播变化刷新（任务进行中对话框固定为捕获项，不跟随）：
    // 换行、装载完、转空三个时机同一条动作，共用一个刷新出口
    connect(m_controller, &MpvController::playlistPosChanged, this,
            &MainWindow::refreshAiSubtitleFile);
    connect(m_controller, &MpvController::durationChanged, this,
            &MainWindow::refreshAiSubtitleFile);
    connect(m_controller, &MpvController::idleActive, this, &MainWindow::refreshAiSubtitleFile);

    // N143：字幕浏览器面板开关——勾选态即可见性，收口与导航器同款
    m_subtitleBrowserAction = act(AM::Id::SubtitleBrowser);
    connect(m_subtitleBrowserAction, &QAction::toggled, this, [this](bool on) {
        if (on)
            ensureSubtitleBrowser();
        else
            destroySubtitleBrowser();
    });
    // 播放态与 ffmpeg 路径推给面板（存在才推；面板不可见时它只存态不取数）。
    // 切文件不单列触发点：轨道表推两趟（卸载时空表管清空、装载后新表管重取）已带上新路径
    connect(m_controller, &MpvController::tracksChanged, this,
            [this](const QString &path, const QList<MpvController::TrackInfo> &tracks) {
                if (!m_subtitleBrowser)
                    return;
                m_subtitleBrowser->setTracks(path, tracks,
                                             subtitleRequestContext(livePlayingEntity(), path));
            });
    connect(m_controller, &MpvController::idleActive, this, [this](bool active) {
        if (m_subtitleBrowser && active)
            m_subtitleBrowser->setMediaIdle();
    });
    connect(m_controller, &MpvController::subDelayChanged, this, [this](double delay) {
        if (m_subtitleBrowser)
            m_subtitleBrowser->setSubDelay(delay);
    });
    connect(m_controller, &MpvController::timePosChanged, this, [this](double seconds) {
        if (m_subtitleBrowser)
            m_subtitleBrowser->setTimePos(seconds);
    });

    // 全屏：F11/视图菜单/Esc/双击四路共用——勾选触发即转投单一入口，勾选位真值由
    // applyPlacementSideEffects 回写
    m_fullscreenAction = act(AM::Id::Fullscreen);
    connect(m_fullscreenAction, &QAction::toggled, this, [this](bool on) {
        if (on != fullscreen())
            requestAlternatePlacement(WindowPlacement::Fullscreen);
    });
    // 小窗：I/视图菜单/Esc/关闭钮多路共用
    m_miniAction = act(AM::Id::MiniWindow);
    connect(m_miniAction, &QAction::toggled, this, [this](bool on) {
        if (on != mini())
            requestAlternatePlacement(WindowPlacement::Mini);
    });
    // N160：先效果后属性（echo 幂等）；覆盖态内条目不可达（互切后恒显但语义由
    // 形态收口吸收），快捷键仍可达由强制分支吸收并回写勾选位
    m_ontopAction = act(AM::Id::OnTop);
    connect(m_ontopAction, &QAction::toggled, this, [this](bool on) {
        if (fullscreen()) {
            m_frameBackend->applyTopmost(false);
            m_controller->setProperty(QStringLiteral("ontop"), false);
            QSignalBlocker blocker(m_ontopAction);
            m_ontopAction->setChecked(false);
            return;
        }
        if (mini()) {
            const bool topmost = m_frameBackend->supportsTopmost();
            m_frameBackend->applyTopmost(topmost);
            m_controller->setProperty(QStringLiteral("ontop"), topmost);
            QSignalBlocker blocker(m_ontopAction);
            m_ontopAction->setChecked(topmost);
            return;
        }
        m_frameBackend->applyTopmost(on);
        m_controller->setProperty(QStringLiteral("ontop"), on);
        m_osd->show(on ? tr("Always on Top: On") : tr("Always on Top: Off"));
    });
    // 无置顶协议的平台：条目照常显示但禁用（快捷键随之失效、勾选恒 false）
    if (!m_frameBackend->supportsTopmost()) {
        m_ontopAction->setEnabled(false);
        QSignalBlocker blocker(m_ontopAction);
        m_ontopAction->setChecked(false);
    }
    // 菜单栏开关：勾选态即偏好
    connect(act(AM::Id::MenuBar), &QAction::toggled, this, [this](bool on) {
        m_menuBarVisibleTruth = on;
        applyFrame();
    });
    // 状态信息叠加层：转发 script-message 给 mpv 侧 stats 脚本，插件不持有开关状态
    connect(act(AM::Id::ToggleStats), &QAction::triggered, this, [this] {
        m_controller->command({QStringLiteral("script-message-to"), QStringLiteral("stats"),
                               QStringLiteral("display-stats-toggle")});
    });
    // N123：画面比例七项——写入形态取该档声明的菜单文案（"4:3" 等即合法写入形态，
    // 原样交 mpv 归一化收账）；命中档的勾选态由下一次菜单装配按属性回填
    connect(act(AM::Id::AspectOriginal), &QAction::triggered, this, [this] {
        m_controller->setProperty(QStringLiteral("video-aspect-override"), QStringLiteral("no"));
    });
    for (const AspectPreset &p : kAspectPresets) {
        connect(act(p.id), &QAction::triggered, this, [this, p] {
            m_controller->setProperty(QStringLiteral("video-aspect-override"),
                                      m_actions->menuText(p.id));
        });
    }
    connect(act(AM::Id::AspectCustom), &QAction::triggered, this, &MainWindow::onCustomAspectRatio);
    // N123：五档窗口尺寸倍率（一次性命令；全屏 / 无视频的早退在 applyWindowScale 内）
    for (const WindowScale &s : kWindowScales) {
        connect(act(s.id), &QAction::triggered, this, [this, s] { applyWindowScale(s.factor); });
    }
    // 收尾：首个尺寸推送前一律禁用，避免启动瞬间误启用
    updateWindowScaleActions();

    // Esc 隐绑定经管理器取用，守卫逻辑留主窗口：任一替代形态内退出（同值请求即 Leave
    // 回 base），弹出菜单打开时 Esc 由 popup 自行消费
    connect(m_actions->shortcut(AM::Id::Escape), &QShortcut::activated, this, [this] {
        const WindowPlacement cur = placement();
        if (cur == WindowPlacement::Fullscreen || cur == WindowPlacement::Mini)
            requestAlternatePlacement(cur);
    });
    // N6：±5 秒隐绑定 seek，守卫逻辑留主窗口（停止态无播放位置可寻址）
    connect(m_actions->shortcut(AM::Id::SeekForward), &QShortcut::activated, this,
            [this] { seekRelative(+5); });
    connect(m_actions->shortcut(AM::Id::SeekBackward), &QShortcut::activated, this,
            [this] { seekRelative(-5); });

    // N102：About 由主窗自建、不经登记表——判据见 ActionManager.h 头注释（无改绑
    // 需求的入口不进键位表，免得在快捷键编辑器里白占一行）
    m_aboutAction = new QAction(tr("&About"), this);
    connect(m_aboutAction, &QAction::triggered, this, [this] { AboutDialog(this).exec(); });

    // N151：检查更新入口同 About 判据——主窗自建、不进登记表；无条件走手动入口，
    // 检查中再触发只把已有对话框带到前台
    m_checkUpdatesAction = new QAction(tr("Check for Updates…"), this);
    connect(m_checkUpdatesAction, &QAction::triggered, this, [this] { showUpdateDialog(true); });

#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
    // N150：安装器入口同 About 判据——主窗自建、不进登记表
    m_installDependenciesAction = new QAction(tr("Install Optional Dependencies…"), this);
    connect(m_installDependenciesAction, &QAction::triggered, this,
            &MainWindow::openDependencyInstaller);
    // 退出路径：置取消旗、abort、对作业线程做有界等待（超时故意泄漏）
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_dependencyJob)
            m_dependencyJob->shutdown(2000);
    });
#endif
}

// N119：菜单栏装配——六个顶级菜单是常驻实例（既有语义与 N85 的过滤都挂在实例上），
// 只换内容不重建容器；内容挂 aboutToShow，打开时所见即当前状态
void MainWindow::createMenuBar() {
    // 菜单栏自行消费按下事件，主窗 mousePressEvent 的冒泡兜底够不到它：不在此复位，
    // 焦点会原地留在播放列表，方向键回不到全局音量模式。分支语义见 eventFilter。
    // N156：挂显式成员 m_menuBar（容器内），不得再经 QMainWindow::menuBar()
    m_menuBar->installEventFilter(this);

    for (const MenuSpec::Group &group : MenuSpec::kGroups) {
        QMenu *menu = m_menuBar->addMenu(tr(group.title));
        connect(menu, &QMenu::aboutToShow, this,
                [this, menu, group] { renderMenuGroup(*menu, group); });
        // 同步时没有可见条目的顶层菜单会被系统标记为隐藏、此后再也点不开（N139），
        // 故菜单栏归系统的平台装配后先填一次
        if (Platform::menuBarIsSystemOwned())
            renderMenuGroup(*menu, group);
    }
}

// N119：按描述表装配一个菜单段——先 clear 再逐条填，不连任何信号（动作的连接住
// connectActions，动态段的连接随条目现连、随 clear() 消亡）。两个渲染面同一份判定
void MainWindow::renderMenuGroup(QMenu &menu, const MenuSpec::Group &group) {
    menu.clear();
    renderMenuItems(menu, group.items);
}

void MainWindow::renderMenuItems(QMenu &menu, std::span<const MenuSpec::Item> items) {
    using Kind = MenuSpec::Item::Kind;
    for (const MenuSpec::Item &item : items) {
        // 形态项恒显，其余裁剪按产品形态判
        if (item.hiddenIn(fullscreen(), mini()))
            continue;
        switch (item.kind) {
        case Kind::Action:
            // N160：勾选态随展开现读回填，QSignalBlocker 防反触写属性
            if (item.action == ActionManager::Id::OnTop) {
                QSignalBlocker blocker(m_ontopAction);
                m_ontopAction->setChecked(
                    m_controller->propertyFlag(QStringLiteral("ontop"), false));
            }
            menu.addAction(m_actions->action(item.action));
            break;
        case Kind::About:
            menu.addAction(m_aboutAction);
            break;
        case Kind::InstallDependencies:
#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
            menu.addAction(m_installDependenciesAction);
#endif
            break;
        case Kind::CheckUpdates:
            menu.addAction(m_checkUpdatesAction);
            break;
        case Kind::Separator:
            menu.addSeparator();
            break;
        case Kind::Filters:
            buildFilterSection(menu);
            break;
        case Kind::Tracks:
            buildTrackSection(menu);
            break;
        case Kind::Chapter:
            buildChapterSection(menu);
            break;
        case Kind::Aspect:
            buildAspectSection(menu);
            break;
        case Kind::Tools:
            buildToolSection(menu);
            break;
        case Kind::SubMenu:
            // N123：条目全为主实例，递归只建容器；子菜单与父菜单共用同一套裁剪与渲染
            renderMenuItems(*menu.addMenu(tr(item.title)), item.children);
            break;
        }
    }
}

// N119：视频区右键菜单入口——整棵现建、建完即渲染、exec 即毁，动作仍是共享主实例。
// 弹出前把焦点归回基线；弹层父指针挂 window()（pitfalls：transient parent 链）
void MainWindow::showVideoContextMenu(const QPoint &globalPos) {
    resetFocusBaseline();
    QMenu root(window());
    for (const MenuSpec::Group &group : MenuSpec::kGroups)
        renderMenuGroup(*root.addMenu(tr(group.title)), group);
    // 点视频区关菜单的左键不重放给视频区，避免再触发单击暂停
    root.setNoReplayFor(m_videoWidget);
    root.exec(globalPos);
}

// 隐藏偏好不被退出推翻
void MainWindow::applyMenuBarVisibility() {
    // 菜单栏归系统时不写可见性：setVisible(false) 会连全局菜单一起清空（N139）
    if (Platform::menuBarIsSystemOwned())
        return;
    m_menuBar->setVisible(m_menuBarVisibleTruth && !isAlternatePlacement(placement()));
}

// 菜单栏归系统时真相恒为可见（存量 ini 的 false 否则会永久藏掉全局菜单，而开关已置灰），
// 开关同步勾上并置灰
void MainWindow::initMenuBarOwnership() {
    if (!Platform::menuBarIsSystemOwned())
        return;
    m_menuBarVisibleTruth = true;
    QAction *action = m_actions->action(ActionManager::Id::MenuBar);
    QSignalBlocker blocker(action);
    action->setChecked(true);
    action->setEnabled(false);
}

// 形态判读取产品形态（X11 直发全屏期 Qt 恒记最大化、Wayland 程序性几何写会清状态位）；
// 普通与小窗画边框、铺满屏面的两态不画。改容器边距会动 minimumSizeHint()，小窗进入
// 须在本函数之后冲刷布局再下发几何
void MainWindow::applyFrame() {
    if (!m_titleBar) // 装配序即防线：构造装配前无触发路径，此处仅兜异常序
        return;
    const WindowPlacement cur = placement();
    // 装饰归系统的形态（mac 非迷你态）没有自绘边环与自绘标题带（N139）
    const bool systemChrome = m_frameBackend->systemOwnsChrome();
    // 边距只留 1px 边框线；4px 热区由系统命中测试（Windows）或 EdgeGestureWatch 的子控件
    // 边缘转发（Linux）承担；边环由中央容器收口
    const int edge = App::windowBorderWidth();
    const bool frameActive = !fillsScreen(cur) && !systemChrome;
    m_centralFrame->setContentsMargins(frameActive ? QMargins(edge, edge, edge, edge) : QMargins());
    if (cur == WindowPlacement::Fullscreen)
        m_titleBar->setMode(WindowTitleBar::Mode::Floating);
    else if (cur == WindowPlacement::Mini)
        m_titleBar->setMode(WindowTitleBar::Mode::Mini);
    else
        m_titleBar->setMode(WindowTitleBar::Mode::Normal);
    m_titleBar->setMaximizedIndicator(cur == WindowPlacement::Maximized);
    // 装饰归系统时标题带只在迷你壳现身（无框壳唯一的退出入口），自绘平台恒可见；
    // 全屏期控件在浮窗宿主内，宿主不 show 即不上屏（N139）
    m_titleBar->setVisible(!systemChrome);
    // 菜单显隐与菜单按钮显隐同源：按钮只在 Normal 态按偏好出现（覆盖态的菜单
    // 隐藏是形态使然，不是偏好；组件内还会按模式再裁一道）
    applyMenuBarVisibility();
    m_titleBar->setMenuButtonVisible(!m_menuBarVisibleTruth);
    // 最大化态 DWM 忽略圆角偏好，不另设特判
    m_frameBackend->setRounded(cur != WindowPlacement::Fullscreen);
    update();
}

// N156：整窗底色与 1px 边框。父绘走顶层窗口 DC，视频 HWND 是它的原生子窗、
// 已由装配末的 raise() 置于同级 Z 序顶端。边框来源分流：圆角生效 →
// DWM 组合器描边（系统色，不手设），不自绘；未生效（Win10
// 属性被拒）或 X11 → 自绘直角描边；铺满屏面的形态（全屏 / 最大化）不画
void MainWindow::paintEvent(QPaintEvent *event) {
    QMainWindow::paintEvent(event);
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Window));
    // 铺满屏面与装饰归系统的形态不描边（mac 迷你壳仍是无框面板，1px 收口留在里面画）；
    // Windows 圆角生效时由 DWM 组合器描边（N139）
    const WindowPlacement cur = placement();
    if (fillsScreen(cur) || m_frameBackend->systemOwnsChrome() || m_frameBackend->roundedCorners())
        return;
    QPen pen(AppearanceManager::windowFrameBorder(palette()), App::windowBorderWidth());
    pen.setCosmetic(true); // 1 设备像素：高缩放下不发虚
    p.setPen(pen);
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}

// 最大化·还原统一动作（标题栏 Qt 点击与原生 NC 释放共用）。替代形态内即请求退出，
// 普通 / 最大化态按原语义切换；切换是普通几何命令，先作废在途计划与残留快照
void MainWindow::toggleMaximizeRestore() {
    const WindowPlacement current = placement();
    if (isAlternatePlacement(current)) {
        requestAlternatePlacement(current); // 同值 → Leave 回 base
        return;
    }
    // 纯窗口态操作：不写 mpv 镜像属性，与镜像回灌冷却无关
    abandonPlacementPlan();
    const WindowPlacement to = current == WindowPlacement::Maximized ? WindowPlacement::Normal
                                                                     : WindowPlacement::Maximized;
    m_placementState.setCurrentNonAlternate(to);
    applyFrame();
    applyPlacementSideEffects(); // 勾选镜像随形态单点重算（普通域不动置顶、不弹 OSD）
    startPlacementPlan(current, to);
}

// ---- N156：手势路由与自驱动环路 ----

// 环路未启动时多余信号空转吸收
void MainWindow::dispatchGesture(GesturePhase phase, GestureKind kind, Qt::Edges edges,
                                 const QPoint &globalPos) {
    if (fullscreen())
        return; // 全屏无手势（浮窗接管）；最大化不早退——原生 Move 即 restore-drag
    if (m_frameBackend->nativeGestures()) {
        if (phase == GesturePhase::Begin) {
            if (kind == GestureKind::Move) {
                m_frameBackend->beginSystemMove(globalPos);
                return;
            }
            // 无原生原语时落自驱动环路（N139：Cocoa 无 startSystemResize）
            if (m_frameBackend->beginSystemResize(edges, globalPos))
                return;
        } else if (m_gestureMode == GestureMode::None) {
            return; // 原生平台的零散 Update / End（无环路）照旧空转吸收
        }
    }
    switch (phase) {
    case GesturePhase::Begin:
        if (m_gestureMode != GestureMode::None)
            return; // 环路活跃期间新请求空转吸收
        beginGesture(kind, edges, globalPos);
        break;
    case GesturePhase::Update:
        updateGesture(globalPos);
        break;
    case GesturePhase::End:
        finishGesture();
        break;
    }
}

// 自驱动环路起步：记起点矩形与全局鼠标位。按下到超阈值期间无任何几何下发，
// 现读即起点，无陈旧锚问题
void MainWindow::beginGesture(GestureKind kind, Qt::Edges edges, const QPoint &globalPos) {
    m_gestureMode = kind == GestureKind::Move ? GestureMode::Move : GestureMode::Resize;
    m_gestureEdges = edges;
    m_gestureOriginRect = geometry();
    m_gesturePressPos = globalPos;
}

// 自驱动环路推进：raw 由起点矩形按鼠标总位移得到（判距基准恒为未吸附原始位，
// 杜绝自反馈——同 WM_MOVING 第①条纪律）。mini 走 FrameMetrics 纯函数
// 实时吸附 / 保比（文件内常量传参）；允许拖出工作区（N68 第 8 条：
// 用户拖动不钳回）。普通态自由移动 / 缩放，不保比、不吸附，只按
// minimumSizeHint() 与工作区上限钳制。每一步即精确终态，视频区经 resizeEvent
// 请求合并落位跟随
void MainWindow::updateGesture(const QPoint &globalPos) {
    if (m_gestureMode == GestureMode::None)
        return;
    const QPoint delta = globalPos - m_gesturePressPos;
    const bool miniGesture = mini();
    if (m_gestureMode == GestureMode::Move) {
        const QRect raw = m_gestureOriginRect.translated(delta);
        if (miniGesture) {
            move(FrameMetrics::miniSnappedTopLeft(raw, screen()->availableGeometry(),
                                                  App::miniSnapDistancePx()));
        } else {
            move(raw.topLeft()); // 普通态：不吸附
        }
        return;
    }
    // Resize：被拖边按位移移动、对边固定，得到未修正提案。setLeft/setTop 改尺寸
    // （moveLeft/moveTop 只平移不改尺寸，左/上拖动会退化成整窗移动）；角部两轴同效
    QRect raw = m_gestureOriginRect;
    if (m_gestureEdges & Qt::LeftEdge)
        raw.setLeft(raw.left() + delta.x());
    if (m_gestureEdges & Qt::TopEdge)
        raw.setTop(raw.top() + delta.y());
    if (m_gestureEdges & Qt::RightEdge)
        raw.setRight(raw.left() + raw.width() - 1 + delta.x());
    if (m_gestureEdges & Qt::BottomEdge)
        raw.setBottom(raw.top() + raw.height() - 1 + delta.y());
    QRect target = raw;
    if (miniGesture) {
        target = FrameMetrics::miniResizedRect(raw, m_gestureEdges, videoRatio(),
                                               App::miniMinWidth(), screen()->availableGeometry());
    } else {
        // 普通态：布局最小尺寸与工作区上限两道钳制，不保比。钳制锚在
        // 被拖轴的对边（右 / 下缘固定，左 / 上到限停住）——setWidth / setHeight
        // 锚左上，左 / 上拖动的钳制会拖着对边平移整窗（与 miniResizedRect 的
        // "被拖轴对边为锚"同一语义）
        const QSize minHint = minimumSizeHint();
        target =
            QRect(raw.topLeft(),
                  raw.size().expandedTo(minHint).boundedTo(screen()->availableGeometry().size()));
        if (m_gestureEdges & Qt::LeftEdge)
            target.moveRight(raw.right());
        if (m_gestureEdges & Qt::TopEdge)
            target.moveBottom(raw.bottom());
    }
    setGeometry(target);
}

// 自驱动环路收尾：清状态，无末次修正（步步精确）
void MainWindow::finishGesture() {
    m_gestureMode = GestureMode::None;
    m_gestureEdges = {};
    m_gestureOriginRect = QRect();
    m_gesturePressPos = QPoint();
}

void MainWindow::connectController() {
    connect(m_controller, &MpvController::timePosChanged, this, [this](double v) {
        m_timePos = v;
        updateTimeDisplay();
        // per-tab 记忆：持续刷新播放中 tab 的进度（纯内存，落盘发生在保存时）。
        // v>0 守卫：STOP 的 time-pos 失效事件（归零 0.0）先于 playlist-pos 失效
        // 到达时不得把记忆覆写为 0，否则停止动作本身会销毁续播进度。
        // 默认 tab 也记录（pt>=0），但仅进程内有效——持久化侧天然跳过索引 0
        const int pt = m_playlist->playingTabIndex();
        if (pt >= 0 && m_playlistPos >= 0 && v > 0.0)
            m_playlist->recordPlayback(pt, m_playlistPos, v);
    });
    connect(m_controller, &MpvController::durationChanged, this, [this](const QString &, double v) {
        m_duration = v;
        updateTimeDisplay();
        if (v <= 0.0) {
            // 停止/卸载后时长失效，进度条归零（C1）；时间显示由 updateTimeDisplay 处理
            QSignalBlocker blocker(m_progressSlider);
            m_progressSlider->setValue(0);
        }
        // 会话恢复的挂起 seek：仅当就绪的 duration 属于目标条目时执行一次，
        // 避免被其他条目（如加载过程中的瞬态条目）的 duration 事件误导
        if (m_pendingSeekRow >= 0 && v > 0.0 && m_playlistPos == m_pendingSeekRow) {
            const double target = m_pendingSeekTime;
            m_pendingSeekRow = -1;
            m_pendingSeekTime = -1.0;
            m_controller->command(
                {QStringLiteral("seek"), QString::number(target), QStringLiteral("absolute")});
        }
    });
    connect(m_controller, &MpvController::pauseChanged, this, [this](bool paused) {
        applyPlayIcon(paused);
        // N7 #1：播放↔暂停 OSD（仅播放态互切，起停由 #2/#3 去重覆盖）。单击引发的
        // 回声同样入队，OSD 与属性回声同刻出现（N113）
        if (m_playlistPos >= 0)
            m_osd->queue(OsdController::Priority::PlayPause, paused ? tr("Pause") : tr("Play"));
    });
    connect(m_controller, &MpvController::pausedForCacheChanged, m_cacheOsd,
            &CacheStatusOsd::onPausedForCacheChanged); // N153：缓冲状态显隐判据
    connect(m_controller, &MpvController::seekingChanged, m_cacheOsd,
            &CacheStatusOsd::onSeekingChanged); // N153
    connect(m_controller, &MpvController::cacheUnderrunChanged, m_cacheOsd,
            &CacheStatusOsd::onCacheUnderrunChanged); // N153
    connect(m_controller, &MpvController::volumeChanged, this, [this](double v) {
        QSignalBlocker blocker(m_volumeSlider);
        // N108：勾选曲线时回流反算为显示百分比——下发 f(P) 后收到同一 V，反算回
        // P（幂等），滑条恒显示等价百分比
        m_volumeSlider->setValue(qRound(m_quadraticVolumeCurve ? Util::Volume::mpvToMpc(v) : v));
        // B14：推送仅同步滑条，OSD 已移至用户动作统一入口 applyVolume 直显
    });
    // N38：静音推送仅作状态联动（勾选 + 图标），OSD 同 B14 由用户动作路径直显
    connect(m_controller, &MpvController::muteChanged, this, &MainWindow::applyMuteState);
    // R3：音量上限（mpv volume-max）推送，同步滑条量程
    connect(m_controller, &MpvController::volumeMaxChanged, this,
            [this](double v) { applyVolumeMax(qRound(v)); });
    connect(m_controller, &MpvController::playlistChanged, m_playlist,
            &PlaylistWidget::setPlaylist);
    // N60 §2.2：屏障 reply 的终点对账**直投 playlist**（与上一行同一接收者）——
    // 吞域与对账的保序前提系于"两者投进同一 GUI 队列、按投递序处理"，不得绕本窗转调
    connect(m_controller, &MpvController::pushBarrierResult, m_playlist,
            &PlaylistWidget::onPushBarrier);
    // 播放态列表长度变化影响步进启停（A16）
    connect(m_controller, &MpvController::playlistChanged, this,
            [this](const QVariantList &) { updateNavigationActions(); });
    // N25：回刷差异收编后镜像重新与 mpv 序列一致，但 playlist-pos 值不变不再推送，
    // pos 推送时刻按旧镜像取的错名会挂到下一次切条目——收编即刷新一次标题与 OSD
    connect(m_playlist, &PlaylistWidget::playingListAdopted, this, &MainWindow::updateNowPlayingUi);
    connect(m_controller, &MpvController::playlistPosChanged, this, [this](int pos) {
        const bool switchedItem = pos != m_playlistPos; // B9：实际换条目（值不变 mpv 不推送）
        m_playlistPos = pos;
        updateNavigationActions(); // 播放/停止态切换与位置变化（A16）
        // 轨道子菜单启用态派生自正播实体（N96），而实体正是随本信号落定的：控件状态必须
        // 随其派生输入一起刷新。只靠 endFile 那次调用会停在"实体尚未更新"的瞬间，
        // 停止态能否复位就全押在 mpv 各属性推送的先后上（无依据）
        updateTrackButton();
        // N8 Part5：停止态禁用进度条并归位 0；播放态恢复可用
        m_progressSlider->setEnabled(pos >= 0);
        if (pos < 0) {
            QSignalBlocker progressBlocker(m_progressSlider);
            m_progressSlider->setValue(0);
        }
        if (pos >= 0) {
            m_playedThisSession = true; // A13：标记本进程发生过播放
            // per-tab 记忆：记录播放目标 tab 的最后播放项（默认 tab 仅进程内）。
            // B9 Part2：换条目瞬间 m_timePos 尚是上一条的残留值（≈其片尾），
            // 以 0 起记新槽位待新条目 time-pos 回填，防接续窗口内停止污染记忆
            const int pt = m_playlist->playingTabIndex();
            if (pt >= 0)
                m_playlist->recordPlayback(pt, pos, switchedItem ? 0.0 : m_timePos);
            // N45 §2.9：切曲归位——手动上一 / 下一与自动续播一律把浏览路径归位到
            // 队列根层并滚动到正播项（仅实际换条目时；两次切曲之间可自由浏览）
            if (switchedItem && pt >= 0)
                m_playlist->revealPlayingItem();
            // 启动后首次检测到播放（如命令行参数打开文件）：切换到正在播放的 tab
            if (!m_startupPlaybackCheckDone) {
                m_startupPlaybackCheckDone = true;
                const int pt = m_playlist->playingTabIndex();
                if (pt >= 0 && m_playlist->currentIndex() != pt)
                    m_playlist->requestTab(pt); // N19：忙时排队，空闲补执行
            }
            // N7 #2 + N8 Part1：起播/切文件 OSD 与窗口标题同源（helper 收敛，
            // 真实文件名含后缀，不用 media-title）
            updateNowPlayingUi();
            // 强制重置播放暂停按钮状态
            bool paused = m_controller->propertyFlag("pause", true);
            applyPlayIcon(paused);
        }
    });
    // B9 Part1：整表自然播完（EOF）即清进度留记忆项，播放按钮即可从头播；
    // 手动停止/四步式等 reason≠eof 不触发。判定点即本事件，零事件顺序依赖；
    // 中间条目接续时清除结果旋即被 playlistPosChanged 的换条目起记覆盖，无副作用。
    // m_playlistPos>=0 守卫排除启动期与已停止态
    connect(m_controller, &MpvController::endFile, this, [this](int reason) {
        if (reason == MPV_END_FILE_REASON_EOF && m_playlistPos >= 0)
            m_playlist->clearResumeProgress(m_playlist->playingTabIndex());
    });
    // B18：文件卸载即重置会话态（所有 reason 无条件）——tracks / marks /
    // duration 绑定当前文件，卸载即失效；时序与现行 observe NONE 推送一致
    // （卸载瞬间清空，新文件 FILE_LOADED 回填），切换间隙与停止态均无陈旧残留。
    // 只动会话态，不触碰播放列表仓（档案冻结语义见规格 2.7.2）
    connect(m_controller, &MpvController::endFile, this, [this](int) {
        m_timePos = 0.0;
        m_duration = 0.0;
        updateTimeDisplay();
        {
            // 与 durationChanged(0.0) 旧复位分支同款：不触发用户感知的 moved 信号
            QSignalBlocker blocker(m_progressSlider);
            m_progressSlider->setValue(0);
        }
        m_tracks.clear();
        updateTrackButton();
        m_marks->setChapters({});
        updateChapterSlider();
    });
    // 列表播完或停止后 mpv 进入空闲，复位播放按钮与进度条（C1）
    connect(m_controller, &MpvController::idleActive, this, [this](bool active) {
        if (active) {
            applyPlayIcon(true);
            QSignalBlocker blocker(m_progressSlider);
            m_progressSlider->setValue(0);
            // N8 Part5：停止态禁用进度条（与 C1 归零同点）
            m_progressSlider->setEnabled(false);
            // N8 Part1：无正在播放内容，标题恢复基名（N91：退出区间内不夺走"正在关闭"标题）
            if (!m_closing)
                setWindowTitle(App::name());
            // N7 #3：停止 OSD（单源去重，playlistPos -1 不触发，以 m_playlistPos>=0 为守卫）
            if (m_playlistPos >= 0)
                m_osd->queue(OsdController::Priority::Stop, tr("Stop"));
        }
    });

    // N67：播放态喂给光标自动隐藏（另起 connect，不并入既有 lambda——两机制互不纠缠）
    connect(m_controller, &MpvController::pauseChanged, m_cursorHider, &CursorAutoHider::setPaused);
    connect(m_controller, &MpvController::idleActive, m_cursorHider, &CursorAutoHider::setIdle);

    // N107：悬停缩略图的播放侧事实下发与会话收口（各通路独立 connect，不并入
    // 既有 lambda——判据与生命周期互不纠缠）
    connect(m_controller, &MpvController::fileLoaded, this, [this] {
        // N107 §4：装载完成查条目能力位并一次性下发，此后该文件生命周期内不再查询。
        // 行号与 tab 现读（镜像时序不可靠，与 forwardReportSegment 同款口径）
        const PlaylistEntity::Ptr e = livePlayingEntity();
        m_thumbs->setSource(m_controller->currentPlayingPath(), e && e->supportsSecondaryDecode());
    });
    connect(m_controller, &MpvController::durationChanged, this,
            [this](const QString &, double v) { m_thumbs->setDuration(v); });
    // N110：喂缩略图的是**片源像素尺寸**，不是信号载荷的有效尺寸——第二 core
    // 呈现未拉伸的像素帧（N110 §四-3.1），故经源尺寸出口现读再喂
    connect(m_controller, &MpvController::videoSizeChanged, this, [this](int, int) {
        const QSize src = m_controller->sourceVideoSize();
        m_thumbs->setVideoSize(src.width(), src.height());
    });
    connect(m_controller, &MpvController::endFile, this,
            [this](int) { m_thumbs->invalidateSession(); });
    connect(m_controller, &MpvController::idleActive, this, [this](bool active) {
        if (active)
            m_thumbs->invalidateSession();
    });

    connect(m_playlist, &PlaylistWidget::playRequested, this, &MainWindow::onPlayRequested);
    // N54：书签层级定位的两种结局——播放决策三档与失败策略都在本类（widget 只切层
    // 与定位，不知道 mpv 现状，也不报错）
    connect(m_playlist, &PlaylistWidget::levelItemReady, this, &MainWindow::onLevelItemReady);
    connect(m_playlist, &PlaylistWidget::levelItemFailed, this, &MainWindow::onLevelItemFailed);
    connect(m_playlist, &PlaylistWidget::filesAdded, this, &MainWindow::onFilesAdded);
    connect(m_playlist, &PlaylistWidget::removeRequested, this, &MainWindow::onRemoveRequested);
    connect(m_playlist, &PlaylistWidget::clearRequested, this, &MainWindow::onClearRequested);
    // N104：失败显影的标与清——按串口收在 PlaylistWidget（unwrap 在口内做），
    // 发射方在事件线程，AutoConnection 落 queued 到 GUI 线程
    connect(m_controller, &MpvController::playFailed, m_playlist, &PlaylistWidget::markPlayFailed);
    connect(m_controller, &MpvController::fileLoaded, m_playlist, &PlaylistWidget::clearPlayFailed);
    // N4：四步式第一步——排序/清理播放中 tab 前下发停止
    connect(m_playlist, &PlaylistWidget::stopRequested, this,
            [this]() { m_controller->command({QStringLiteral("stop")}); });
    // N4：元数据回填路由——按正播实体定位全局仓条目（推送数据覆写）。
    // N56 §2.7：键取正播实体的 key()（与条目存储键同形，防止写入幻影条目）；
    // playlist-pos 推送先于文件装载完成，duration 到达时镜像必已就位
    // B18：0 秒（FILE_LOADED 读不到）同其余 4 项一样走"读取失败即清空"，
    // 故不在此拦截；卸载路径不发 0.0（PropDuration 跳过 NONE），档案不受影响
    connect(m_controller, &MpvController::durationChanged, m_playlist,
            [this](const QString &, double sec) {
                if (const auto e = playingEntity())
                    m_playlist->applyDuration(e->key(), sec);
            });
    // N18：其余 mpv 元数据（media-metadata / file-format / tracks / chapters）
    // 不再回填 PlaylistWidget——属性对话框改读 MediaInfoHelper 缓存，
    // 轨道数据由 MainWindow::m_tracks 持有，章节由 MarkAggregator 持有。
    // MpvController 端信号保留，仍服务上述消费者。
    // N13/N14：轨道列表驱动菜单与按钮状态
    connect(m_controller, &MpvController::tracksChanged, this,
            [this](const QString &, const QList<MpvController::TrackInfo> &tracks) {
                m_tracks = tracks;
                updateTrackButton();
            });
    // N15：章节
    connect(m_controller, &MpvController::chaptersChanged, this,
            [this](const QString &, const QList<MpvController::ChapterInfo> &list) {
                // 去重+排序在聚合器内完成（严格 == 保留首项，规则单一持有）
                m_marks->setChapters(list);
                updateChapterSlider();
                // 菜单勾选：timePosChanged 常驻驱动（§3.7），重建在 aboutToShow
            });
    connect(m_bookmarkMgr, &BookmarkManager::changed, this, [this] {
        m_marks->invalidate();
        updateChapterSlider();
        updateChapterMenuState();
        if (m_bookmarkEditor)
            m_bookmarkEditor->refresh();
    });
    // duration 变更影响滑条比例与添加书签可用态（全局快捷键 P 不依赖菜单展开）。
    // 置脏：duration 是文件装载完成信号之一（path 已就位），保证切换后
    // 按新文件惰性重查一次
    connect(m_controller, &MpvController::durationChanged, this, [this](const QString &, double) {
        m_marks->invalidate();
        updateChapterSlider();
        updateChapterMenuState();
    });
    // N15 §3.7：菜单打开期间勾选随播放进度实时单选切换
    // （聚合器有缓存、菜单未展开时 actions 为空，代价可忽略）
    connect(m_controller, &MpvController::timePosChanged, this,
            [this](double) { updateChapterMenuChecked(); });
    connect(m_controller, &MpvController::playlistPosChanged, this, [this](int) {
        // 换行即换文件：章节随文件走，先清除防旧文件章节残留
        // （新文件 chapter-list 装载后经 chaptersChanged 回填；spec §4.2）
        m_marks->setChapters({});
        updateChapterMenuState();
        updateChapterSlider();
    });
    connect(m_controller, &MpvController::idleActive, this, [this](bool) {
        // 停止即无当前文件：清除章节（spec §4.2，playlistPosChanged(-1) 已先行）
        m_marks->setChapters({});
        updateChapterMenuState();
        updateChapterSlider();
    });

    // N10/B16/N40：起播拿到分辨率即适配窗口。尺寸信号经控制器去重收口（事件驱动 +
    // 与上次已发布值比对），只在真实变化时到达、且每次都是一致对——原"单发定时器
    // 合并两属性突发"的适配缓冲已随之删除，此处直连触发。
    // N121：on_preloaded 的预估值提前走同一入口；预估值由 GUI 线程直连发射，
    // hook 等它完成才放行，权威值随后照常校正
    connect(m_controller, &MpvController::videoSizeChanged, this, &MainWindow::applyVideoSize);
    connect(m_controller, &MpvController::preloadVideoSizeHint, this, &MainWindow::applyVideoSize,
            Qt::DirectConnection);
    // 停止态步进以选中 tab 为基准，切换 tab 需刷新启停（A16）
    connect(m_playlist, &QTabWidget::currentChanged, this,
            [this](int) { updateNavigationActions(); });
    // 条目数已变：刷新导航启停；播放中行号未变时 mpv 不推送 playlist-pos，
    // 标题总数在这里按镜像重算
    connect(m_playlist, &PlaylistWidget::contentsChanged, this, [this]() {
        updateNavigationActions();
        refreshWindowTitle();
    });
    // mpv 侧退出：补保存会话后再结束事件循环（A6）
    connect(m_controller, &MpvController::mpvShutdown, this, &MainWindow::onMpvShutdown);
    // N87：console 开关 → 键盘让位（控制器观察 user-data/mpv/console/open）
    connect(m_controller, &MpvController::consoleOpenChanged, this,
            &MainWindow::onConsoleOpenChanged);
    // fullscreen 镜像分派（外部写入与注册初值同走此路）：与产品形态比对，等值即吸收
    // 自身回灌；true 请求进入替代形态（小窗态即互切），false 在全屏时请求退出。
    // 首帧前窗口未落定，只回写真相、不发起切换（快照不得采构造期几何）
    connect(m_controller, &MpvController::fullscreenChanged, this, [this](bool fs) {
        if (fs == fullscreen())
            return;
        // 冷却窗内的异值即快输入链上的回声（属性变更事件不带来源，回灌与外部写同形）：
        // 按真相把镜像写回，不发起切换——自激只可能由这一路进来，用户请求不经此路
        if (placementEchoSuppressed() || !m_firstShowDone) {
            applyPlacementSideEffects();
            return;
        }
        requestAlternatePlacement(WindowPlacement::Fullscreen);
    });
    // ontop 镜像分派：无 Qt 侧真相，幂等即守卫；全屏恒撤顶、迷你在支持的平台恒置顶、
    // 普通态驱动 applyTopmost
    connect(m_controller, &MpvController::ontopChanged, this, [this](bool on) {
        if (!m_frameBackend->supportsTopmost()) {
            // 窗口永不可能置顶，写值只回写真值、不碰窗口
            if (on)
                m_controller->setProperty(QStringLiteral("ontop"), false);
            return;
        }
        const WindowPlacement cur = placement();
        if (cur == WindowPlacement::Fullscreen) {
            m_frameBackend->applyTopmost(false);
            if (on)
                m_controller->setProperty(QStringLiteral("ontop"), false);
            return;
        }
        if (cur == WindowPlacement::Mini) {
            m_frameBackend->applyTopmost(true);
            if (!on)
                m_controller->setProperty(QStringLiteral("ontop"), true);
            return;
        }
        m_frameBackend->applyTopmost(on);
    });
    // 小窗镜像分派：等值吸收回灌；true 请求进入替代形态（含互切），false 在小窗时
    // 请求退出；冷却窗内与首帧前同样只回写真相
    connect(m_controller, &MpvController::miniWindowChanged, this, [this](bool v) {
        if (v == mini())
            return;
        if (placementEchoSuppressed() || !m_firstShowDone) {
            applyPlacementSideEffects();
            return;
        }
        requestAlternatePlacement(WindowPlacement::Mini);
    });
    // N161：启动种子——让外部脚本自启动即读到确定初值
    m_controller->setProperty(QString::fromLatin1(App::miniWindowProperty), false);
}

// N56：注册表维护（自 PlaylistWidget 上移装配顶点）。读 ini 两项构建 HttpClient
// 缺省参数并 provide。初装配（构造期）与重装配（设置变更）共用：覆盖式更新，
// 注册表身份恒定——实体持有的 registry 指针不变，下一次求值 resolve 即得新 client；
// 在途单请求不受影响（旧 client 副本随任务存活），条目粒度切换，可接受（N35 §2.3）
void MainWindow::provideHttpServices() {
    int timeoutSec = App::remoteTimeoutSecDefault();
    bool ignoreSsl = App::ignoreHttpsErrorsDefault();
    if (!App::paths().iniFile().isEmpty()) {
        QSettings s(App::paths().iniFile(), QSettings::IniFormat);
        bool ok = false;
        const int v = s.value(QStringLiteral("remoteTimeoutSec"), timeoutSec).toInt(&ok);
        if (ok && v >= 1 && v <= 120) // 与设置目录 range 同界，读侧自钳
            timeoutSec = v;
        ignoreSsl = s.value(QStringLiteral("ignoreHttpsErrors"), ignoreSsl).toBool();
    }
    HttpClient::Config cfg;
    cfg.timeoutMs = timeoutSec * 1000; // ini 记秒，Config 记毫秒（N34）
    cfg.ignoreSslErrors = ignoreSsl;
    m_registry->provide<HttpClient>(std::make_shared<HttpClient>(cfg));
}

// N36：遍历策略同路——读 ini 构建 TraversalPolicy 快照 provide 进同一注册表；
// 取值侧在 DirProvider::enumerate 起始处 resolve
void MainWindow::provideTraversalPolicy() {
    int depthLimit = App::recursiveDepthLimitDefault();
    if (!App::paths().iniFile().isEmpty()) {
        QSettings s(App::paths().iniFile(), QSettings::IniFormat);
        bool ok = false;
        const int v = s.value(QStringLiteral("recursiveDepthLimit"), depthLimit).toInt(&ok);
        // 读侧自钳：上界与设置目录 range 同源（见 Constants.h）；下界恒 0
        if (ok && v >= 0 && v <= App::recursiveDepthLimitMax())
            depthLimit = v;
    }
    auto policy = std::make_shared<TraversalPolicy>();
    policy->depthLimit = depthLimit;
    m_registry->provide<TraversalPolicy>(std::move(policy));
}

// N115：style / colorScheme 两键的运行期读取点（初始 apply 在插件入口完成）
void MainWindow::applyAppearanceFromIni() {
    if (App::paths().iniFile().isEmpty())
        return;
    QSettings settings(App::paths().iniFile(), QSettings::IniFormat);
    m_appearance->apply(
        settings.value(QStringLiteral("style"), App::interfaceStyleDefault()).toString(),
        settings.value(QStringLiteral("colorScheme"), App::colorSchemeDefault()).toString());
}

// N56：设置对话框 ini 键变更入口（自 PlaylistWidget 上移）——命中相关键时重读
// ini 覆盖注册表内部实例，下一次求值即生效
void MainWindow::onPluginIniKeysChanged(const QStringList &keys) {
    if (keys.contains(QStringLiteral("remoteTimeoutSec")) ||
        keys.contains(QStringLiteral("ignoreHttpsErrors")))
        provideHttpServices();
    if (keys.contains(QStringLiteral("recursiveDepthLimit")))
        provideTraversalPolicy();
    // N142：库路径变更——未加载则当场生效（失败重试也走这一遍），已加载由 preload 自己
    // 判要不要提示下次启动生效
    if (keys.contains(externalToolIniKey(ExternalTool::MediaInfo)))
        reloadMediaInfoLibrary();
    // N143：ffmpeg 路径变更——重解析并推送取数模块，下一次取数即按新路径
    if (keys.contains(externalToolIniKey(ExternalTool::Ffmpeg)) && m_subtitleExtractor)
        m_subtitleExtractor->setFfmpegPath(resolvedFfmpegPath());
    // 上报开关不再逐键枚举（N99）：账目行命中的键在同步通路内过滤，新增行零改动
    syncReporterSwitches(keys);
    // 音量族这两项都只读 ini：配置文件为空串即整段跳过（与同函数邻居
    // provideHttpServices / provideTraversalPolicy 同一守卫口径）
    if (!App::paths().iniFile().isEmpty()) {
        QSettings settings(App::paths().iniFile(), QSettings::IniFormat);
        // 滚轮 / 方向键音量步长（N5）改动即时生效：变更后重读，下一次步进即按新值
        if (keys.contains(QStringLiteral("volumeWheelStep")) ||
            keys.contains(QStringLiteral("volumeKeyStep"))) {
            m_volumeWheelStep =
                settings.value(QStringLiteral("volumeWheelStep"), App::volumeWheelStepDefault())
                    .toInt();
            m_volumeKeyStep =
                settings.value(QStringLiteral("volumeKeyStep"), App::volumeKeyStepDefault())
                    .toInt();
        }
        // N108：曲线开关——信号只带确有变化的键，仍先读值比对（读不到即保持当前态，
        // 零副作用）；套用后重算量程（越界由 setRange 钳制，那一格经 applyVolume 播报
        // 钳后值），再以钳后的当前显示值按新曲线直发（不经 applyVolume——曲线开关自身
        // 不播 OSD、不弹提示）
        if (keys.contains(QStringLiteral("quadraticVolumeCurve"))) {
            const bool on = settings
                                .value(QStringLiteral("quadraticVolumeCurve"),
                                       App::quadraticVolumeCurveDefault())
                                .toBool();
            if (on != m_quadraticVolumeCurve) {
                m_quadraticVolumeCurve = on;
                updateVolumeSliderRange();
                pushVolume(m_volumeSlider->value());
            }
        }
        // 切档只作用当前实例，不广播；已入队请求保持接收时的模式
        if (keys.contains(QLatin1String(MultiOpen::kIniKey)))
            m_instanceChannel->applyMode(
                MultiOpen::parse(settings.value(QLatin1String(MultiOpen::kIniKey)).toString()));
        // N107：悬停缩略图开关运行期切换——关：会话机当场收掉在飞会话并停定时器；
        // 开：下一次悬停即生效，无须重启。开关不参与主播放路径的任何判断
        if (keys.contains(QStringLiteral("hoverThumbnail"))) {
            const bool on =
                settings.value(QStringLiteral("hoverThumbnail"), App::hoverThumbnailDefault())
                    .toBool();
            if (on != m_hoverThumbnailEnabled) {
                m_hoverThumbnailEnabled = on;
                m_thumbs->setEnabled(on);
            }
        }
        // N155：Tools 菜单开关——更新成员，下一次展开按新值构建
        if (keys.contains(QStringLiteral("showMpvMenuData"))) {
            m_showMpvMenuData =
                settings.value(QStringLiteral("showMpvMenuData"), App::showMpvMenuDataDefault())
                    .toBool();
        }
        // N157：透传开关运行期切换——开：置 window-dragging=no；关：清 grab 与
        // mpv 侧按住残留。reevaluateOverlays 只在全屏起作用
        if (keys.contains(QStringLiteral("forwardMouseEvents"))) {
            const bool on =
                settings
                    .value(QStringLiteral("forwardMouseEvents"), App::forwardMouseEventsDefault())
                    .toBool();
            if (on != m_forwardMouseEvents) {
                m_forwardMouseEvents = on;
                if (on)
                    m_controller->setProperty(QStringLiteral("window-dragging"), false);
                else
                    clearForwardedMouseState();
                reevaluateOverlays();
            }
        }
        // N113：OSD 形态运行期切换——同值 setMode 内部即返（零副作用）；离开当前
        // 形态的清除由控制器自管，立即生效、无须重启
        if (keys.contains(QStringLiteral("osdMode"))) {
            const auto mode = OsdController::modeFromIniValue(
                settings.value(QStringLiteral("osdMode"), App::osdModeDefault()).toString());
            m_osd->setMode(mode);
            m_cacheOsd->setEnabled(mode != OsdController::Mode::Off);
        }
        // N115：样式 / 配色即时生效（与启动期同一 helper；分支不设门禁——低版本
        // 触发后配色步不在编，无副作用）
        if (keys.contains(QStringLiteral("style")) || keys.contains(QStringLiteral("colorScheme")))
            applyAppearanceFromIni();
    }
}

// N99：上报开关的变更通路与启动期初值共用——遍历 ReporterSwitchCatalog（登记、读值与
// 聚合的单点），命中 changedKeys 的行（空表即全读，启动期那一路）后 queued 改驱动器
// 启用表、切闸门。这条通路一律不判断据、不起线程——判据只在起播那一处重查
// （maybeBootReportDriver）；线程未起时这次调用只是把表改掉，启动后按新表运作。
// queued 投递走 functor 形态：改名 / 改签名交给编译器，不落字符串查找
void MainWindow::syncReporterSwitches(const QStringList &changedKeys) {
    const bool filter = !changedKeys.isEmpty();
    const QHash<QString, bool> values = readReporterSwitchValues(App::paths().iniFile());
    for (const ReporterSwitch &row : reporterSwitches()) {
        if (filter && !changedKeys.contains(QLatin1String(row.iniKey)))
            continue; // 本次变更未命中该行：表值不变，不重投
        const QString key = QLatin1String(row.reporterKey);
        const bool enabled = values.value(key);
        QMetaObject::invokeMethod(
            m_reportDriver, [d = m_reportDriver, key, enabled] { d->setKeyEnabled(key, enabled); },
            Qt::QueuedConnection);
    }
}

// N74：起播段的转发。投递路由要的"在播哪一册"是模型知识——正播实体的归属（收编
// 进默认 tab 的项交**原列表**身份，那才是加工这条播放形态、持凭据、在册报告者所在的
// 一册；与书签那种"承诺归属 = 正播 tab"不同物）。不从播放串反推：直发形态（不经转接）
// 的串里没有列表身份，靠串就等于只对转接条目成立。行号取 playlist-pos **现读**而非
// 缓存的 m_playlistPos——后者随 playlistPosChanged 的 queued 推送更新，与该信号同源
// 的 FILE_LOADED 先后无文档保证，取晚了会认错条目归属（认错即串账，正是本路由要防的）。
// 归属解析的判据（实体键级判等防"缓存载荷 + 现读行号"错配、非默认 tab 回落、默认 tab
// 不猜）收在 PlaybackReporterRegistry::resolveSourceUuid——与 claimsSource 同族的纯
// 谓词，随注册表进测试库（N99），本函数只剩取数与投递
void MainWindow::forwardReportSegment(const QString &path) {
    const QString identity = StreamTransit::unwrap(path);
    const int tab = m_playlist->playingTabIndex();
    const PlaylistEntity::Ptr entity = livePlayingEntity();
    const Playlist *playing = m_playlist->listOf(tab);
    const QUuid listUuid = PlaybackReporterRegistry::resolveSourceUuid(
        entity, identity, playing ? playing->uuid() : QUuid());
    // functor 形态投递（N99）：改名 / 改签名交给编译器，不落字符串查找；队列语义
    // 与入队次序不变
    QMetaObject::invokeMethod(
        m_reportDriver, [d = m_reportDriver, path, listUuid] { d->beginSegment(path, listUuid); },
        Qt::QueuedConnection);
}

// N74：线程启动判据的唯一重查点。判据 = 注册表里有在册报告者 且 账目聚合判"有任一
// 启用"（ReporterSwitchCatalog::anyEnabled，与驱动器 keyEnabled 同口径——未登记的
// 键按启用处理，"判据判全关而驱动器按启用投"的分裂从规则单点消除）；两条件齐且闸门
// 仍是 Unbooted 才起线程——只看键会在人人常驻一条线程（绝大多数用户没配任何 Jellyfin
// 列表），只看注册表则配置被关的用户也白常驻。起线程后 queued 投一次 beginCollecting，
// 折叠快照当场收敛成"此刻在播的这一条"，Start 即刻发出。
// 两条已知且刻意保留的形状：
// ① 判据读的是工作线程置位的闸门，beginCollecting 又是 queued 的——工作线程还没
//    处理第一条时连续两次起播，两次都读到 Unbooted、各调一次 start()。不另设本类
//    私有的"已起旗"：Qt 对 QThread::start() 明写"线程已在运行即无操作"，重复的
//    beginCollecting 亦自带闸门守卫，两处都落在无害；加一枚旗只是把一个已被文档
//    担保的幂等再担保一遍。
// ② hasEntry 廉价（无 I/O）排在 ini 现读之前：为假的多数用户连 ini 都不读。判据
//    现读 ini、不设缓存成员（只在起播前执行几次，少一份状态少一处漂移）；读法经
//    readReporterSwitchValues 与变更通路同源（ini 不可用即整表落各行 defaultValue）
void MainWindow::maybeBootReportDriver() {
    if (m_reportDriver->gate() != PlaybackReportDriver::Gate::Unbooted)
        return; // 已启动（Running / Gated / Dead）：启动一次即不再销毁
    if (!m_reporters->hasEntry())
        return; // 无在册报告者：无损失可谈（服务器续播点靠 Progress 与超时收尾）
    const QHash<QString, bool> values = readReporterSwitchValues(App::paths().iniFile());
    std::vector<QString> registeredKeys; // 未经任何过滤的全部在册键（anyEnabled 的契约）
    for (const auto &entry : m_reporters->snapshot())
        registeredKeys.push_back(entry.key);
    if (!anyEnabled(values, registeredKeys))
        return;
    // 启动协议（start + queued 投 beginCollecting）收进驱动器（N99）：两步必须同在，
    // 如今同一个方法保证；m_thread 自此不出本类
    m_reportDriver->boot();
}

void MainWindow::openFiles() {
    // N9：过滤器模式由全局媒体扩展名清单生成（与 DirProvider 默认值同源）
    const QString patterns = Util::extensionPatterns(App::defaultMediaExtensions()).join(u' ');
    QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Open File"), QString(), tr("Media files (%1);;All files (*)").arg(patterns));
    if (files.isEmpty())
        return; // 对话框取消
    // Qt 来源：拿到即转原生分隔符（B15），逐文件加工
    for (QString &f : files)
        f = Util::Url::toNative(f);
    playFilesFromPaths(files);
}

// N131：与 openFiles 共用尾部收口，差别只在来源——条目可以是本地路径也可以是任意
// 链接 / 协议，故不按后缀过滤（输入的 .m3u、edl:// 之类要原样喂进去）
void MainWindow::openUrls() {
    OpenUrlDialog dlg(tr("Open URL"), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    playFilesFromPaths(dlg.entries());
}

// N97：对话框入口与视频区拖放共用的播放收口（原 openFiles 尾部四步）。
// 集合为空一步都不进：切 tab 的两步排在 onPlayRequested 之前，不先判空会"什么都没播"
// 却把前台 tab 切到默认列表
void MainWindow::playFilesFromPaths(const QStringList &files) {
    if (files.isEmpty())
        return;
    // N11：主菜单打开文件固定落点默认播放列表——清旧内容与续播记忆后重灌，
    // 随即整表开播（他 tab 播放中被抢占切换）；多选按对话框原始返回顺序从首项播起。
    // 有意不走 addFiles：绕开落点漂移与播放中 append 语义，拖放/右键添加不受影响。
    // N56 §2.7：setDefaultTabFiles 回传实体表，播放入口改传实体表
    const PlaylistEntity::List entities = m_playlist->setDefaultTabFiles(files);
    m_playlist->markPlayingTab(0);
    m_playlist->requestTab(0); // Q2 裁决：抢占切换时激活态同步跳到默认 tab（N19 忙时排队）
    onPlayRequested(entities, 0, 0, -1.0);
}

// 通道所有权转归主窗（此前随 QApplication 兜底），此后 m_instanceChannel 恒有效
void MainWindow::attachInstanceChannel(InstanceChannel *channel) {
    channel->setParent(this);
    m_instanceChannel = channel;
    connect(channel, &InstanceChannel::requestReady, this, &MainWindow::onInstanceRequest);
    // 其他 tab 批次在途时请求挂起，忙结后续投
    connect(m_playlist, &PlaylistWidget::busyChanged, this, [this](bool busy) {
        if (!busy)
            m_instanceChannel->resumeDeferred();
    });
}

// macOS 的 raise + activateWindow 由 Qt 落到 Cocoa 系统 activate 语义
void MainWindow::restoreActivateWindow() {
    if (isMinimized()) {
        // 只摘最小化位：showNormal 会连最大化一起还原
        setWindowState(windowState() & ~Qt::WindowMinimized);
        show();
    }
    raise();
    activateWindow();
}

// 他 tab 批次在途时挂起请求（忙结续投）；默认 tab 在途照常执行，由执行体作废
void MainWindow::onInstanceRequest(const QStringList &files, MultiOpen::Mode mode) {
    if (m_playlist->isBusy() && m_playlist->busyJobTabIndex() != 0) {
        m_instanceChannel->deferRequest();
        return;
    }
    if (!files.isEmpty()) {
        if (mode == MultiOpen::Mode::ReplaceAndPlay) {
            playFilesFromPaths(files);
        } else if (mode == MultiOpen::Mode::AppendToDefault) {
            const PlaylistWidget::AppendResult outcome = m_playlist->appendToDefaultTab(files);
            if (m_playlist->playingTabIndex() != 0) {
                // 目标不是默认列表：整表重建队列，从本批首项起播
                m_playlist->markPlayingTab(0);
                m_playlist->requestTab(0);
                onPlayRequested(outcome.entities, 0, outcome.firstNewIndex, -1.0);
            }
        }
    }
    // 无文件即唤起请求：只恢复、激活主窗，不改播放与列表
    restoreActivateWindow();
    m_instanceChannel->finishRequest();
}

QImage MainWindow::grabScreenshotOrNotify() {
    // N78：取图失败（空闲态无视频 / 命令报错 / 载荷异常）统一在此出 OSD，
    // 两个入口槽只看空图短路
    const QImage img = m_controller->screenshotRaw();
    if (img.isNull())
        m_osd->show(tr("No screenshot available"));
    return img;
}

void MainWindow::copyScreenshotToClipboard() {
    const QImage img = grabScreenshotOrNotify();
    if (img.isNull())
        return;
    QApplication::clipboard()->setImage(img); // 与 FilterListWidget / PlaylistWidget 同源
    m_osd->show(tr("Screenshot copied to clipboard"));
}

void MainWindow::saveScreenshotToFile() {
    // 先取图：失败即 OSD 报错，不弹对话框
    const QImage img = grabScreenshotOrNotify();
    if (img.isNull())
        return;

    // 预填名：<在播文件名去后缀>_<yyyyMMdd_HHmmss_zzz>。在播路径走 N61 唯一出口
    // currentPlayingPath()，末段经 Util::Url::fileName（http(s) 按既有语义解码），
    // completeBaseName 剥一个后缀；末段为空回退 screenshot
    QString base =
        QFileInfo(Util::Url::fileName(m_controller->currentPlayingPath())).completeBaseName();
    if (base.isEmpty())
        base = QStringLiteral("screenshot");
    const QString prefill =
        base + u'_' + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));

    // 固定三档过滤器；首选后缀形如 "*.png" → 取首个。静态 Qt 构建无 webp 编码、
    // qgif 仅解码不可写，故只列该构建可写的三档（png/bmp 内建、jpg 已实测可写）
    const QString filters = QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg);;BMP (*.bmp)");
    // 解析假设依赖本文件内硬编码的过滤器写法：indexOf('(') 取描述里首个括号、
    // 首选后缀恒为 "*.xxx" 两字符前缀（下面的 mid(2) 与之配套）——若改成动态
    // 生成过滤器串，此二处须一并重审
    const auto preferredSuffix = [](const QString &filter) -> QString {
        const int open = filter.indexOf(QLatin1Char('('));
        const int close = filter.indexOf(QLatin1Char(')'), open);
        if (open < 0 || close < 0)
            return QString();
        const QStringList exts =
            filter.mid(open + 1, close - open - 1).split(u' ', Qt::SkipEmptyParts);
        return exts.value(0);
    };
    // 后缀与格式名的映射收口：jpg 与 QImageWriter 的 jpeg 格式名在此对齐
    const auto suffixToFormat = [](const QString &suffix) -> QByteArray {
        if (suffix == QLatin1String("png"))
            return QByteArrayLiteral("png");
        if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
            return QByteArrayLiteral("jpeg");
        if (suffix == QLatin1String("bmp"))
            return QByteArrayLiteral("bmp");
        return QByteArray();
    };

    // 栈上实例（非静态便捷函数）：要连 filterSelected 与读 selectedNameFilter。
    // 起始目录不设置、用系统默认；预填名只含文件名。后缀补齐双保险——Qt 自绘
    // 对话框不自动补后缀，经 defaultSuffix 补；Windows 原生由系统按选中过滤器补
    // （同"无后缀才补"语义，两路不冲突不双补）
    QFileDialog dlg(this, tr("Save Screenshot"), prefill, filters);
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    const auto applyDefaultSuffix = [&dlg, &preferredSuffix](const QString &filter) {
        const QString suffix = preferredSuffix(filter).mid(2); // 去 "*."
        if (!suffix.isEmpty())
            dlg.setDefaultSuffix(suffix);
    };
    applyDefaultSuffix(dlg.selectedNameFilter());
    connect(&dlg, &QFileDialog::filterSelected, &dlg, applyDefaultSuffix);
    if (dlg.exec() != QDialog::Accepted)
        return; // 取消静默返回（无 OSD）
    QString path = dlg.selectedFiles().value(0);
    if (path.isEmpty())
        return;

    // 后缀即格式：以最终后缀定编码器；不受支持 → 按所选过滤器首选后缀补齐，
    // 兜住手删后缀 / 手输怪后缀等全部路径
    QByteArray format = suffixToFormat(QFileInfo(path).suffix().toLower());
    if (format.isEmpty()) {
        const QString preferred = preferredSuffix(dlg.selectedNameFilter()).mid(2);
        if (preferred.isEmpty())
            return; // 理论不可达：过滤器三档的首选后缀均在映射表内
        path += QLatin1Char('.') + preferred;
        format = suffixToFormat(preferred);
    }

    QImageWriter writer(path, format);
    if (!writer.write(img)) {
        OXBOW_LOG_DEBUG() << "screenshot write failed:" << writer.errorString() << path;
        m_osd->show(tr("Failed to save screenshot"));
        return;
    }
    m_osd->show(tr("Screenshot saved"));
}

void MainWindow::locateInQueue(int index, double seekTo, bool startPlaying) {
    if (startPlaying) {
        m_pendingSeekRow = -1; // 丢弃未执行的挂起 seek，防陈旧跳转
        m_pendingSeekTime = -1.0;
    }
    if (index == m_playlistPos) {
        // 同值写 playlist-pos mpv 不推送，改就地 seek；文件已就绪，不走挂起。
        // seekTo<0 语义为从头播：负值 absolute 按手册是"从文件末尾起"，不得透传
        m_controller->command({QStringLiteral("seek"), QString::number(seekTo < 0.0 ? 0.0 : seekTo),
                               QStringLiteral("absolute")});
    } else {
        m_controller->setProperty(QStringLiteral("playlist-pos"), index);
        if (seekTo >= 0.0) {
            // 换条后新文件异步加载，立即 seek 会作用于尚未卸载的旧文件——
            // 挂起待新条目 duration 推送且行号匹配时执行一次
            m_pendingSeekRow = index;
            m_pendingSeekTime = seekTo;
        }
    }
    if (startPlaying) {
        // 同值写 pause 不触发推送，图标需手动更新
        m_controller->setProperty(QStringLiteral("pause"), false);
        applyPlayIcon(false);
    }
}

void MainWindow::togglePause() {
    if (m_playlistPos < 0) {
        // 停止态点播放：目标恒为当前选中的 tab（A8）。
        // 有播放记忆（含默认 tab 的进程内记忆）→ 从记忆项与进度续播；
        // 无记忆 → 选中行优先，否则第一项；不兜底旧播放列表。
        // N9：路径+序号双存解析（序号校验失败按路径寻位）
        // N45 §2.9：先锚定队列根 = 当前浏览层（双击层即队列层），再取队列内容与
        // 续播定位——mpv 侧语义一律实体序
        const int cur = m_playlist->currentIndex();
        m_playlist->markPlayingTab(cur);
        const PlaylistEntity::List entities = m_playlist->queueEntitiesOf(cur);
        if (entities.empty())
            return;
        const double restoreTime = m_playlist->lastTimePosOf(cur);
        int idx = m_playlist->resumeEntityIndexOf(cur);
        if (idx < 0) {
            idx = m_playlist->currentSelectedEntityIndex();
            if (idx < 0 || idx >= int(entities.size()))
                idx = 0;
        }
        // 载入即转移同步目标：mpv 列表回刷写进当前 tab，关闭时 lastListUuid 随之正确；
        // 续播进度经统一入口的挂起 seek 机制恢复
        onPlayRequested(entities, cur, idx, restoreTime > 0.0 ? restoreTime : -1.0);
        return;
    }
    m_controller->command({QStringLiteral("cycle"), QStringLiteral("pause")});
}

void MainWindow::enterStoppedState() {
    // stop 默认会清空播放列表，keep-playlist 标志只停止播放
    m_controller->command({QStringLiteral("stop"), QStringLiteral("keep-playlist")});
    // stop 不改变 pause 属性，按钮图标不会自动更新，手动置为“可播放”态
    applyPlayIcon(true);
}

void MainWindow::stop() { enterStoppedState(); }

void MainWindow::playlistPrev() {
    if (m_playlistPos < 0) {
        stepStopped(false);
        return;
    }
    m_controller->command({QStringLiteral("playlist-prev")});
    // 步进隐含开始播放（A9/A14）：暂停态下新条目继承 pause=yes，显式恢复播放
    m_controller->setProperty(QStringLiteral("pause"), false);
    // 始终选中正在播放的列表（A9；N19 忙时排队）
    const int pt = m_playlist->playingTabIndex();
    if (pt >= 0 && m_playlist->currentIndex() != pt)
        m_playlist->requestTab(pt);
}

void MainWindow::playlistNext() {
    if (m_playlistPos < 0) {
        stepStopped(true);
        return;
    }
    m_controller->command({QStringLiteral("playlist-next")});
    // 同上（A9/A14）
    m_controller->setProperty(QStringLiteral("pause"), false);
    // 始终选中正在播放的列表（A9；N19 忙时排队）
    const int pt = m_playlist->playingTabIndex();
    if (pt >= 0 && m_playlist->currentIndex() != pt)
        m_playlist->requestTab(pt);
}

// 停止态的上一个/下一个（A9/A16）：以当前选中列表为基准步进并开始播放。
// 起点：有记忆取记忆项，否则第 0 项；列表循环开启时首尾互绕，非循环越界无动作。
// N45 §2.9：先锚定队列根 = 当前浏览层，再按队列根层实体序步进
void MainWindow::stepStopped(bool next) {
    const int cur = m_playlist->currentIndex();
    m_playlist->markPlayingTab(cur);
    const PlaylistEntity::List entities = m_playlist->queueEntitiesOf(cur);
    if (entities.empty())
        return;
    int base = m_playlist->resumeEntityIndexOf(cur);
    if (base < 0 || base >= int(entities.size()))
        base = 0;
    int target = base + (next ? 1 : -1);
    if (currentLoopMode() == QLatin1String("playlist")) {
        if (target < 0)
            target = int(entities.size()) - 1; // 首项上一个 → 绕尾项
        else if (target >= int(entities.size()))
            target = 0; // 尾项下一个 → 绕首项
    } else if (target < 0 || target >= int(entities.size())) {
        return;
    }
    onPlayRequested(entities, cur, target, -1.0);
}

// A16：上一/下一动作三路联动启停（矩阵见 specs/A16.md）。
// 仅操作这两个动作，不得触碰其他动作的禁用逻辑（如全屏期导航器守卫）
void MainWindow::updateNavigationActions() {
    const bool loop = currentLoopMode() == QLatin1String("playlist");
    QAction *prevAction = m_actions->action(ActionManager::Id::PrevFile);
    QAction *nextAction = m_actions->action(ActionManager::Id::NextFile);

    if (m_playlistPos >= 0) {
        // 播放/暂停态：以 mpv 实际列表为准（长度取正在播放 tab 的镜像）
        const int pt = m_playlist->playingTabIndex();
        const int count = pt >= 0 ? int(m_playlist->queueEntitiesOf(pt).size()) : m_playlistPos + 1;
        prevAction->setEnabled(loop || m_playlistPos > 0);
        nextAction->setEnabled(loop || m_playlistPos < count - 1);
        return;
    }

    // 停止态：以当前选中 tab 为准；空列表无视 LOOP 双禁用。
    // N45：基准按队列根层实体序（resumeEntityIndexOf）
    const int cur = m_playlist->currentIndex();
    const PlaylistEntity::List entities = m_playlist->queueEntitiesOf(cur);
    if (entities.empty()) {
        prevAction->setEnabled(false);
        nextAction->setEnabled(false);
        return;
    }
    int base = m_playlist->resumeEntityIndexOf(cur);
    if (base < 0 || base >= int(entities.size()))
        base = 0; // 与 stepStopped 起点归一规则一致
    prevAction->setEnabled(loop || base > 0);
    nextAction->setEnabled(loop || base < int(entities.size()) - 1);
}

void MainWindow::seekReleased() {
    m_seeking = false;
    const double percent = m_progressSlider->value() / 10.0;
    m_controller->command(
        {QStringLiteral("seek"), QString::number(percent), QStringLiteral("absolute-percent")});
    // N7 #7：进度跳转 OSD（固定 hh:mm:ss）。N8 Part5：duration<=0 分支已删——
    // 停止态滑条禁用后不可达，残余场景（直播流）下 absolute-percent 本就无效
    if (m_duration > 0.0)
        m_osd->show(
            tr("Seek: %1")
                .arg(Util::Time::formatTimePercent(m_duration * percent / 100.0, m_duration)));
}

void MainWindow::setPlaylistVisible(bool visible) {
    const WindowPlacement cur = placement();
    if (cur == WindowPlacement::Mini) {
        // 小窗期显隐切换整体忽略：面板是隐藏态，照走 A20 联动会把小窗向右撑宽、比例与
        // 几何单源全破。真相成员不动，退出仍按进窗前的可见性恢复；勾选态按真相回写，
        // 免得 Ctrl+L 把动作勾成与实况分叉
        QSignalBlocker toggleBlocker(m_playlistToggle);
        m_playlistToggle->setChecked(m_playlistVisibleTruth);
        QSignalBlocker actionBlocker(m_playlistAction);
        m_playlistAction->setChecked(m_playlistVisibleTruth);
        return;
    }
    if (cur == WindowPlacement::Fullscreen) {
        // N119 §3.1：全屏期同一开关只写真相，不碰 splitter 与窗口几何；勾上不立即显示，
        // 等右缘触发。取消须无条件立即收起——重评的保活判据 cursorOnPlaylist 会让光标
        // 停在面板上时不收，"取消 = 两态都关"就此落空。按钮与动作是两条独立勾选链
        // （bindButton 只同步 enabled），按真相各回写一次（A12）
        m_playlistVisibleTruth = visible;
        if (!visible)
            setOverlayShown(Overlay::Playlist, false);
        {
            QSignalBlocker toggleBlocker(m_playlistToggle);
            m_playlistToggle->setChecked(visible);
        }
        {
            QSignalBlocker actionBlocker(m_playlistAction);
            m_playlistAction->setChecked(visible);
        }
        reevaluateOverlays();
        return;
    }
    // 普通域几何命令：先作废在途计划，否则旧离开计划落定时把本次宽度改动写回旧快照
    abandonPlacementPlan();
    if (visible) {
        // 锚点必须在改变可见性前取：setVisible 只让布局失效、重排可能异步，
        // 晚读会拿到已被挤窄的宽度（A20 坑 2）
        const int leftW = m_splitter->widget(0)->width();
        m_playlist->setVisible(true);
        applyPlaylistGeometry(true, leftW);
    } else {
        // 隐藏路径不采集：普通态下隐藏前实测宽即真相，替代形态下不该采
        const int leftW = m_splitter->widget(0)->width();
        m_playlist->setVisible(false);
        applyPlaylistGeometry(false, leftW);
    }
    // 三个控件的状态统一由本函数收口（A12）：启动恢复路径不经过
    // 按钮→动作链，若不同步 QAction，两者分叉会导致首次点击空转
    m_playlistVisibleTruth = visible; // N66：窗口态可见性真相成员（唯一写点，saveSettings 读此）
    {
        QSignalBlocker blocker(m_playlistToggle);
        m_playlistToggle->setChecked(visible);
    }
    QSignalBlocker actionBlocker(m_playlistAction);
    m_playlistAction->setChecked(visible);
}

// ---- A20：播放列表显隐几何联动 ----

// 播放列表显隐的几何联动：左 pane（视频区）宽度保持不变，展开所需宽度全部由
// 主窗口向右扩展承担；工作区不足时先压视频区至下限，触底后再压播放列表宽度并
// 按实测值改写记忆。全屏/最大化/窗口未显示时不动几何
void MainWindow::applyPlaylistGeometry(bool expanding, int leftAnchor) {
    if (placement() != WindowPlacement::Normal)
        return;         // 几何只在普通态联动（覆盖态托管 / 最大化铺满 / 小窗单源）：仅显隐
    if (!isVisible()) { // 构造期（启动恢复）：外框尺寸与所在屏均不可靠（N1⑥ 同类）
        if (expanding)
            m_playlistGeometryPending = true;
        return;
    }

    // A20 修正：先收口布局再改几何，否则 resize 被旧最小宽钳出横跳、视频区被动右扩
    settleLayoutNow(m_playlist);

    const QRect avail = screen()->availableGeometry();
    const int frameW = frameGeometry().width() - width(); // 外框水平装饰
    const int maxClientW = avail.width() - frameW;        // 客户区宽度上限（桌面宽度）
    const int handle = m_splitter->handleWidth();
    const int nonSplit = qMax(0, width() - m_splitter->width()); // 水平非分栏占位
    const int overhead = handle + nonSplit;
    const int videoMinW = kVideoDefaultSize.width(); // 480，视频区最小宽度
    const int pMin = m_playlist->minimumWidth();     // 220

    int p = m_normalLayout.playlistWidth > 0 ? m_normalLayout.playlistWidth : kPlaylistDefaultWidth;
    int videoW = leftAnchor; // 左 pane（视频区）目标宽度
    int clientW;
    if (expanding) {
        clientW = qMin(leftAnchor + p + overhead, maxClientW);      // ① 工作区宽度封顶
        videoW = qMax(1, qMin(leftAnchor, clientW - p - overhead)); // ② 先压视频区
        if (videoW < videoMinW) {                                   // 视频区触底 → 再压播放列表
            videoW = videoMinW;
            p = qMax(pMin, qMin(p, maxClientW - videoW - overhead)); // ③ 压缩播放列表宽度
            clientW = qMin(videoW + p + overhead, maxClientW);
        }
    } else {
        // 隐藏后左 pane 独占分栏区（把手随隐藏项隐去），窗口宽度收回
        clientW = qMin(leftAnchor + nonSplit, maxClientW);
        videoW = qMax(1, clientW - nonSplit);
    }

    // 迭代收敛（B16 同款）：不写死"把手宽度 / splitter 边距 / 非视频域恒定"等假设，
    // 每步读两 pane 实测宽度补残差（只看视频区会在其触底时把缺口漏给列表），最多 3 步；
    // 无进展即停，避免受最小尺寸钳制时空转
    int lastAchievedVideo = -1;
    int lastAchievedPlaylist = -1;
    for (int i = 0; i < 3; ++i) {
        resize(qMax(minimumWidth(), clientW), height());
        if (layout())
            layout()->activate();
        if (expanding)
            m_splitter->setSizes({videoW, p}); // 增量必须显式交给播放列表（A20 事实 2）
        if (layout())
            layout()->activate();
        const int achievedVideo = m_splitter->widget(0)->width();
        const int achievedPlaylist = expanding ? m_playlist->width() : 0;
        if (achievedVideo == videoW && (!expanding || achievedPlaylist == p))
            break;
        if (achievedVideo == lastAchievedVideo && achievedPlaylist == lastAchievedPlaylist)
            break;
        lastAchievedVideo = achievedVideo;
        lastAchievedPlaylist = achievedPlaylist;
        const int residual =
            expanding ? (videoW + p) - (achievedVideo + achievedPlaylist) : videoW - achievedVideo;
        clientW = qMin(clientW + residual, maxClientW);
    }

    // 记忆按收敛后的实测宽度写回：窗口被最小宽度钳制时目标与实际分叉，
    // 按目标写回会让下次展开/收缩口径错位（评审修订）
    if (expanding)
        notePlaylistSplit();

    // 最小移动收回：宽度变化只可能产生右向越界，仅水平轴实际生效；垂直轴不动
    const QRect fr = frameGeometry();
    const QPoint tl = FrameMetrics::minimalMoveTopLeft(fr, avail);
    if (tl != fr.topLeft())
        move(tl); // move() 对外框坐标（N1⑥），resize() 对客户区坐标（N10）
}

// 退场后的分栏回归：目的地几何到位那一拍按普通态布局真相重排；中间帧写会被 setSizes
// 按比例折算成别的分栏。由 resize / move 事件与计划完成拍排队驱动
void MainWindow::applyPendingPaneRestore() {
    if (!m_paneRestore)
        return;
    if (placement() == WindowPlacement::Mini || !m_playlist->isVisible()) {
        m_paneRestore.reset();
        return;
    }
    // 最大化位在请求拍即置位，不说明目的地配置已到，须另见几何事件
    const bool atBase =
        placement() == WindowPlacement::Maximized
            ? windowState().testFlag(Qt::WindowMaximized) && m_paneRestore->sawGeometry
            : width() == m_paneRestore->clientWidth;
    if (!atBase)
        return;
    // 最大化去向下 setSizes 之和小于当前宽度：余量按 stretch 全归左 pane，列表保持绝对宽
    const int videoW =
        derivedLeftPaneWidth(m_paneRestore->clientWidth, m_paneRestore->playlistWidth);
    m_splitter->setSizes({videoW, m_paneRestore->playlistWidth});
    m_paneRestore.reset();
    notePlaylistSplit();
    // 分栏落定后视频区随之换宽，补一次几何对位（本拍不在窗口 resize 上，不会自动触发）
    requestVideoGeometrySync();
    if (isVisible())
        QCoreApplication::sendPostedEvents(this, kVideoGeometrySyncEvent);
}

// 左 pane 宽由 base 客户区宽与列表宽派生；水平非分栏部分按现布局现算（与客户区宽同步缩放）
int MainWindow::derivedLeftPaneWidth(int baseClientWidth, int playlistWidth) const {
    const int nonSplit = width() - m_splitter->width();
    return qMax(1, baseClientWidth - nonSplit - playlistWidth - m_splitter->handleWidth());
}

// N162：程序性几何变更前的布局收口。主窗最小尺寸缓存在 widget item 里，顶层 activate()
// 的递归失效碰不到（N125 同因），须沿父链逐层标脏、冲掉入队重排，再先失效后激活重钉。
// 只用于程序性几何变更，resizeEvent 不得调用
void MainWindow::settleLayoutNow(QWidget *from) {
    for (QWidget *w = from; w && w != this; w = w->parentWidget())
        w->updateGeometry();
    for (int k = 0; k < 4; ++k) {
        const QSize minBefore = minimumSizeHint();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        if (minimumSizeHint() == minBefore)
            break;
    }
    if (layout()) {
        layout()->invalidate();
        layout()->activate();
    }
}

// 启动几何收口：视频区恰好为默认尺寸 480×320——宽度经 applyPlaylistGeometry
// 一次定死（setSizes 锁定左 pane），高度单独迭代收敛（只动高度：若顺手改宽度，
// splitter 会重新分配、视频区宽度被破坏），最后居中。只在首次 show 执行
void MainWindow::applyStartupGeometry() {
    const int wantW = kVideoDefaultSize.width();
    const int wantH = kVideoDefaultSize.height();
    if (m_playlistGeometryPending) {
        m_playlistGeometryPending = false;
        applyPlaylistGeometry(true, wantW); // 展开：视频区 480 + 播放列表 + 把手
    } else {
        applyPlaylistGeometry(false, wantW); // 隐藏：左 pane 独占，客户区宽 = 480
    }
    // 高度：以占位符实测高度补残差（B16 同款，通常 1 步到位）——视频区镜像已延后到
    // 合并落位，读不到本轮值
    int lastAchieved = -1;
    for (int i = 0; i < 4; ++i) {
        const int delta = wantH - m_videoPlaceholder->height();
        resize(width(), height() + delta);
        if (layout())
            layout()->activate();
        const int achieved = m_videoPlaceholder->height();
        if (achieved == wantH || achieved == lastAchieved)
            break;
        lastAchieved = achieved;
    }
    centerOnScreen();
    // show() 返回后入口即把 wid 交给 mpv：须在嵌入前当场兑现一次，不留未对位的句柄（N162）
    QCoreApplication::sendPostedEvents(this, kVideoGeometrySyncEvent);
}

// 窗口居中到所在屏工作区：外框居中（move 定位外框左上角，故按外框尺寸算）。
// 末尾过一遍最小移动钳回，兜住"窗口比工作区还大"的退化（此时居中会让四周越界）。
// 居中必须是启动几何的最后一步：定宽/定高都会改变外框，先居中会被后续 resize 破坏
void MainWindow::centerOnScreen() {
    // N191：摆位无效的平台（合成器独占顶层位置）跳过居中与钳回，尺寸分量照常兑现
    if (m_frameBackend->positionAuthoritative()) {
        const QRect avail = screen()->availableGeometry();
        const QRect fr = frameGeometry();
        move(avail.left() + (avail.width() - fr.width()) / 2,
             avail.top() + (avail.height() - fr.height()) / 2);
        const QRect after = frameGeometry();
        const QPoint clamped = FrameMetrics::minimalMoveTopLeft(after, avail);
        if (clamped != after.topLeft())
            move(clamped);
    }
}

// 导航器面板显隐（N1 显隐语义 + N3 按需创建生命周期）：零持久化——
// 每次打开都新建实例并定位到主窗口右下角；关闭（菜单/系统关闭钮）
// 统一经 destroyNavigator 复位画面并销毁
void MainWindow::setNavigatorVisible(bool visible) {
    if (visible) {
        ensureNavigator();
        return;
    }
    destroyNavigator();
}

// 首次需要时构造导航器浮窗并接好信号，再走标准显示流程（N1）
void MainWindow::ensureNavigator() {
    if (!m_navigator) {
        m_navigator = new NavigatorPanel(m_controller, videoWidget(), this);
        connect(m_navigator, &NavigatorPanel::panelClosed, this, &MainWindow::destroyNavigator);
    }
    m_navigator->adjustSize();
    m_navigator->show(); // 先显示再定位：定位函数带 isVisible 守卫，隐藏态会被跳过
    repositionNavigator();
    m_navigator->raise();
}

// 统一关闭收口（N3 口径 b，幂等）：复位画面 → 取消菜单勾选 → 销毁置 null。
// 系统关闭钮路径 closeEvent 内已做过一次 requestReset，此处 resetAndHide
// 再触发一次属写零属性幂等空转。QSignalBlocker 防止取消勾选递归回本函数
void MainWindow::destroyNavigator() {
    if (!m_navigator)
        return;
    m_navigator->resetAndHide();
    {
        QSignalBlocker blocker(m_navigatorAction);
        m_navigatorAction->setChecked(false);
    }
    m_navigator->deleteLater();
    m_navigator = nullptr;
}

// N143：字幕浏览器面板按需创建（勾选态即可见性），关闭统一经 destroySubtitleBrowser
// 回写勾选态并销毁（对话框 finished / Esc / 标题栏关闭都落到 finished 信号）
void MainWindow::ensureSubtitleBrowser() {
    if (m_subtitleBrowser) {
        m_subtitleBrowser->show();
        m_subtitleBrowser->raise();
        m_subtitleBrowser->activateWindow();
        return;
    }
    // 取数模块的寿命不随面板开关：条目表缓存因此跨开关存活，重开面板按缓存重建
    if (!m_subtitleExtractor) {
        m_subtitleExtractor = new SubtitleExtractor(this);
        m_subtitleExtractor->setFfmpegPath(resolvedFfmpegPath());
        // 端点解析器注入：取数模块不认识列表与提供者，只认"uuid → 端点"这一条通道
        // （服务线程内起流，满足端点的起流契约）
        m_subtitleExtractor->setEndpointResolver([this](const QUuid &listUuid) {
            return m_relay ? m_relay->endpointFor(listUuid) : nullptr;
        });
    }
    m_subtitleBrowser = new SubtitleBrowserDialog(m_controller, m_subtitleExtractor, this);
    connect(m_subtitleBrowser, &QDialog::finished, this, [this] { destroySubtitleBrowser(); });
    // 打开即按当前播放态取一次数（面板 showEvent 亦会重走，这里补种子状态）
    const QString playingPath = m_controller->currentPlayingPath();
    m_subtitleBrowser->setTracks(playingPath, m_tracks,
                                 subtitleRequestContext(livePlayingEntity(), playingPath));
    m_subtitleBrowser->show();
}

// 统一关闭收口（幂等）：取消菜单勾选 → 取消在飞取数（关 = 取消）→ 销毁置 null。
// QSignalBlocker 防止取消勾选递归回 toggle 槽
void MainWindow::destroySubtitleBrowser() {
    if (!m_subtitleBrowser)
        return;
    {
        QSignalBlocker blocker(m_subtitleBrowserAction);
        m_subtitleBrowserAction->setChecked(false);
    }
    m_subtitleExtractor->cancel();
    m_subtitleBrowser->deleteLater();
    m_subtitleBrowser = nullptr;
}

// ffmpeg 路径解析：选择逻辑住 ExternalTool，本处只读 ini 并注入两目录；设置面路径项
// 变更经 onPluginIniKeysChanged 推送重解析，下一次取数即按新路径
QString MainWindow::resolvedFfmpegPath() const {
    if (App::paths().iniFile().isEmpty())
        return {};
    QSettings settings(App::paths().iniFile(), QSettings::IniFormat);
    return externalToolResolvedPath(
        externalToolSpec(ExternalTool::Ffmpeg),
        settings.value(externalToolIniKey(ExternalTool::Ffmpeg)).toString(), App::paths().iniDir(),
        App::paths().pluginDir());
}

// 照入口同口径读 ini 重预载 MediaInfo：显式路径优先，未配置回落 ini 目录与插件目录
void MainWindow::reloadMediaInfoLibrary() {
    if (App::paths().iniFile().isEmpty())
        return;
    QSettings settings(App::paths().iniFile(), QSettings::IniFormat);
    MediaInfoHelper::preload(settings.value(externalToolIniKey(ExternalTool::MediaInfo)).toString(),
                             App::paths().iniDir(), App::paths().pluginDir());
}

// N151：自动与手动共用的打开函数——startCheck 为真先发起手动检查（打开即"正在
// 检查"），为假直接展示已就绪结果（自动入口）
void MainWindow::showUpdateDialog(bool startCheck) {
    if (startCheck)
        m_updateChecker->checkNow(UpdateChecker::Trigger::Manual);
    if (!m_updateDialog) {
        m_updateDialog = new UpdateDialog(m_updateChecker, this);
        m_updateDialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    m_updateDialog->show();
    m_updateDialog->raise();
    m_updateDialog->activateWindow();
}

#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER

// N150：入口按需建作业与向导；重复点击只前置不重开
void MainWindow::openDependencyInstaller() {
    if (!m_dependencyJob) {
        // 作业构造即无父（moveToThread 的前提，见 startThread），主窗只持指针不接管寿命
        m_dependencyJob = new DependencyInstallJob(nullptr);
        m_dependencyJob->startThread();
    }
    if (m_dependencyWizard) {
        m_dependencyWizard->raise();
        m_dependencyWizard->activateWindow();
        return;
    }
    m_dependencyWizard = new DependencyInstallerWizard(
        m_dependencyJob, App::paths().iniDir(), [this] { refreshInstallerResults(); }, nullptr);
    m_dependencyWizard->show();
}

// 收口刷新：不刷新的话字幕浏览器会用创建时缓存的 ffmpeg 路径直到重启
void MainWindow::refreshInstallerResults() {
    if (m_subtitleExtractor)
        m_subtitleExtractor->setFfmpegPath(resolvedFfmpegPath());
    reloadMediaInfoLibrary();
}

#endif // OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER

// ——N146：AI 字幕生成——

// 对话框按需创建（已在则 show/raise）；任务归主窗持有、首次使用时创建并注入
// N145 同源的端点解析与 ffmpeg 路径出口。关闭即销毁（连到 finished）
void MainWindow::ensureAiSubtitleDialog() {
    if (!m_aiSubtitleJob) {
        m_aiSubtitleJob = new AiSubtitleJob(m_controller, this);
        m_aiSubtitleJob->setEndpointResolver([this](const QUuid &listUuid) {
            return m_relay ? m_relay->endpointFor(listUuid) : nullptr;
        });
        m_aiSubtitleJob->setFfmpegPathProvider([this] { return resolvedFfmpegPath(); });
    }
    if (m_aiSubtitleDialog) {
        m_aiSubtitleDialog->raise();
        m_aiSubtitleDialog->activateWindow();
        return;
    }
    // 对话框不设父窗：带属主的顶层窗进不了任务栏（Windows 侧 owned window 语义，
    // 与窗口类型位无关），置空才有任务栏按钮与最小化落点；销毁链自补——finished
    // 连接 deleteLater 照旧，主窗析构兜底 delete（见析构函数）
    m_aiSubtitleDialog = new AiSubtitleDialog(
        m_aiSubtitleJob, [this] { return aiSubtitleStartContext(); },
        [this] { return aiSubtitleDisplayName(); }, nullptr);
    connect(m_aiSubtitleDialog, &QDialog::finished, this, [this] {
        m_aiSubtitleDialog->deleteLater();
        m_aiSubtitleDialog = nullptr;
    });
    m_aiSubtitleDialog->show();
}

// 点开始那一刻的现读复核：有在播实体、能力位为真；不通过交原因文案（对话框弹
// Cannot start），通过交捕获口现值与显示名。判据走 livePlayingEntity 现读——发车是
// 一次用户动作，镜像可能已被切文件推前
AiSubtitleStartContext MainWindow::aiSubtitleStartContext() const {
    AiSubtitleStartContext context;
    const auto entity = livePlayingEntity();
    if (!entity) {
        context.error = AiSubtitleCatalog::reasonNoPlayingItem();
        return context;
    }
    if (!entity->supportsSecondaryDecode()) {
        context.error = AiSubtitleCatalog::reasonAudioExtractionNotSupported();
        return context;
    }
    context.identity = m_controller->currentPlayingPath();
    context.displayName = entity->fileName();
    return context;
}

// 当前文件行只显示文件名（displayUrl 对本地是整条路径，那一行太长；折叠归对话框）
QString MainWindow::aiSubtitleDisplayName() const {
    if (const auto entity = playingEntity())
        return entity->fileName();
    return {};
}

// 在播目标变化时推一次当前文件行；对话框未开即空操作（任务进行中由对话框自己
// 不跟随，见 AiSubtitleDialog::setCurrentFile）
void MainWindow::refreshAiSubtitleFile() {
    if (m_aiSubtitleDialog)
        m_aiSubtitleDialog->setCurrentFile(aiSubtitleDisplayName());
}

// 浮窗不随属主联动，主窗口移动/缩放时手动跟随并刷新映射。
// 用 frameGeometry（含标题栏外框）锚定：move() 定位的是外框左上角，
// 按客户区尺寸计算会让外框越过主窗口底边约一个标题栏高度
void MainWindow::repositionNavigator() {
    if (!m_navigator || !m_navigator->isVisible())
        return;
    // N191：摆位无效的平台只跳过 move（首次打开由合成器摆位），refresh() 照常——它是
    // 视口矩形与视频区映射的唯一重算点
    if (m_frameBackend->positionAuthoritative()) {
        const QPoint corner = mapToGlobal(QPoint(width(), height()));
        const QRect frame = m_navigator->frameGeometry();
        QPoint pos(corner.x() - frame.width() - 12, corner.y() - frame.height() - 12);
        // 可用区来源是导航器所在屏而非主窗屏，替换最小移动实现时保留口径（A20 3.8）
        const QRect avail = m_navigator->screen()->availableGeometry();
        pos = FrameMetrics::minimalMoveTopLeft(QRect(pos, frame.size()),
                                               avail); // 顺带修正旧实现缺失 +1 的 1px 过移
        m_navigator->move(pos);
    }
    m_navigator->refresh(); // 渲染区域尺寸可能已变，视口矩形需重算
}

void MainWindow::moveEvent(QMoveEvent *event) {
    QMainWindow::moveEvent(event);
    // 迁移途中提前发几何会被系统吞掉，同步落定形态只由 scheduleRestoreRefit 兑现
    if (m_restoreRefitRect && m_frameBackend->geometrySettlesAsynchronously())
        tryRestoreRefit();
    // 先标已见几何事件再泵计划：泵若执行最大化请求，会把此前抵达的配置排除出"已见"
    if (m_paneRestore)
        m_paneRestore->sawGeometry = true;
    // 计划落定推进（xcb 还原矩形分拍抵达，move 拍参与判据）
    pumpPlacementPlan(event->spontaneous());
    if (m_paneRestore) // 分栏重排压在几何落定之后
        QMetaObject::invokeMethod(this, &MainWindow::applyPendingPaneRestore, Qt::QueuedConnection);
    repositionNavigator();
    if (m_thumbs)
        m_thumbs->notifyLeft(); // N107 §2：主窗挪位使热区挪位，无事件按"已离开"起复核
    // 纯移动不改视频矩形，落位只为 OSD 浮窗跟随全局位置（N162）
    requestVideoGeometrySync();
    // OS 驱动的几何当场兑现：模态拖拽循环里 posted 事件整段不派发。须窗口已可见——
    // 构造期有 spontaneous 回声，那时布局未收敛，落位会写进中间态
    if (event->spontaneous() && isVisible())
        QCoreApplication::sendPostedEvents(this, kVideoGeometrySyncEvent);
}

// 撤状态请求的落定判据：configure 回灌表现为自发 resize，且窗口态已回到普通。
// 产品形态另由 m_placementState 持有，此处只判 Qt 侧回灌；写窗口态的那一拍会当场
// 改判据，各兑现分支须逐个现读
bool MainWindow::normalStateSettled(const QResizeEvent *event) const {
    return event->spontaneous() && placement() == WindowPlacement::Normal &&
           !(windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen | Qt::WindowMinimized));
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    // 先标已见几何事件再泵计划：泵若执行最大化请求，会把此前抵达的配置排除出"已见"
    if (m_paneRestore)
        m_paneRestore->sawGeometry = true;
    // 计划先行：落定推进与兑现写都在计划里（两拍兑现即执行器末段的 MiniRect 步骤）。
    // 兑现的拍不进改比；计划悬置期间同样不介入（转换途中的提案不是手势序列）
    const bool redeemed = pumpPlacementPlan(event->spontaneous());
    if (!redeemed && !m_plan) {
        // 最大化倍率命令的落点：撤最大化的 configure 会踩几何，等落定再定尺
        if (m_pendingScaleWant && normalStateSettled(event)) {
            const QSize want = *m_pendingScaleWant;
            m_pendingScaleWant.reset();
            resizeVideoAreaTo(want);
        }
        // 小窗保比：自发 configure 提案经后端挂钩换算（平台差异由挂钩吸收）；
        // 写前登记预期、写后幂等收口
        if (event->spontaneous() && mini()) {
            const QSize target = m_frameBackend->miniAspectSize(event->size(), videoRatio());
            if (target != event->size()) {
                m_frameBackend->expectMiniResize(target);
                resize(target);
                m_frameBackend->noteMiniResize(size());
            }
            // 等比提案：目标即提案，无写也无收口（基准已在 miniAspectSize 内登记）
        }
    }
    // 重适配与真相更新照常逐拍评估：落定拍若被计划消费，本拍几何即落定值
    if (m_restoreRefitRect && m_frameBackend->geometrySettlesAsynchronously())
        tryRestoreRefit();
    noteNormalResize();
    // 分栏重排压在几何落定之后：过渡中间帧还没到 base 宽度，那里落不进去
    if (m_paneRestore)
        QMetaObject::invokeMethod(this, &MainWindow::applyPendingPaneRestore, Qt::QueuedConnection);
    repositionNavigator();
    // N3：主窗 resize 是全屏/还原后视频区对位的可靠最终触发点。只请求合并落位——
    // 同一同步栈内的尺寸变化只写一次，浮窗定位随落位末尾收口
    requestVideoGeometrySync();
    if (event->spontaneous() && isVisible()) // 同 moveEvent
        QCoreApplication::sendPostedEvents(this, kVideoGeometrySyncEvent);
}

// 计划悬置期间几何未落定，不采信；初值取首个满足条件的落定帧，不取构造期几何
bool MainWindow::normalLayoutCapturable() const {
    return placement() == WindowPlacement::Normal && isVisible() &&
           !(windowState() & Qt::WindowMinimized) && !m_plan;
}

// 只采客户尺寸：有待处理的 LayoutRequest 时 splitter 子件宽一遍激活未必收敛，分栏宽只在
// 显式写定点采
void MainWindow::noteNormalResize() {
    if (!normalLayoutCapturable())
        return;
    m_normalLayout.clientSize = size();
}

// 列表隐藏期间保留上一可见值（展开记忆语义）
void MainWindow::notePlaylistSplit() {
    if (!normalLayoutCapturable() || !m_playlist->isVisible())
        return;
    m_normalLayout.playlistWidth = m_playlist->width();
}

// 最大化期间的尺寸推送被 isMaximized 守卫拦下，此处捕获还原瞬间补触发
void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    // N107 §2：主窗最小化同属"没有事件的状态改变"——缩略图宿主窗是主窗的 owned
    // 窗，随 owner 一起隐掉，而带内复核读到的仍是旧几何、判"在"即自续，会话与
    // core 会挂在已 unmap 的窗口上永不销毁（N103 纪律②），故当场收
    if (event->type() == QEvent::WindowStateChange && (windowState() & Qt::WindowMinimized) &&
        m_thumbs)
        m_thumbs->invalidateSession();
    // 插在覆盖态早退守卫之前，覆盖态内部的窗口态转移也幂等重算
    if (event->type() == QEvent::WindowStateChange) {
        applyFrame();
        m_frameBackend->refreshPlacementShell();
    }
    // N116：外观事件走重染，不走下面的窗口态分支（以最后到达的 PaletteChange 收口）
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
        retintIcons();
    // 覆盖态守卫读产品形态：从最大化进全屏或小窗会先 setWindowState，该转移同样表现为
    // “最大化 → 普通态”，须排除；退出时形态已先置回，旧态 NoState 不会误入本分支
    if (event->type() != QEvent::WindowStateChange || isAlternatePlacement(placement()))
        return;
    auto *stateEvent = static_cast<QWindowStateChangeEvent *>(event);
    const bool wasMaximized = stateEvent->oldState() & Qt::WindowMaximized;
    const bool nowNormal =
        !(windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen | Qt::WindowMinimized));
    if (wasMaximized && nowNormal && m_refitAfterMaximize) {
        m_refitAfterMaximize = false;
        scheduleRestoreRefit();
    }
}

// A20：启动几何收口的触发点——首次 show 时 frameGeometry() 与 screen() 才可靠
// （构造期二者均不可信，N1⑥ 同类）。最小化恢复等也会再触发本事件，必须一次性
// 守卫：重复执行会把窗口越推越大、把位置反复拉回居中
void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    // N90：让位态下补装窗口级过滤器——句柄终身稳定后（N156）flags 重建丢过滤器的
    // 成因已退役，保留为幂等兜底
    if (m_inputYielded)
        attachYieldFilter();
    if (m_firstShowDone)
        return;
    m_firstShowDone = true;
    // 创建后补丁：系统边框 / 菜单位 / APPWINDOW / DWM 圆角；原地改 style 不 withdraw
    m_frameBackend->applyCreationFixups();
    applyStartupGeometry();
    // 预置焦点基线：未激活窗口只记 focus_child、不发 FocusIn，激活时兑现；隐藏目标
    // 只被记成 hidden_focus_widget，故必须晚于 show
    resetFocusBaseline();
}

// 视频区几何手动同步（N3）：全屏铺满客户区；普通与小窗（N156）同走布局对位，占位符
// mapTo 主窗后自动含容器边距。N162：唯一落位函数，幂等判断只管 setGeometry（一次写入
// 即一次 SetWindowPos 加一次 mpv VO 重配）；末尾三句定位恒执行——OSD 浮窗按全局坐标
// 定位，纯移动时相对矩形不变也要跟随
void MainWindow::syncVideoGeometry() {
    if (!m_videoWidget || !m_videoPlaceholder)
        return;
    const QRect target = fullscreen() ? rect()
                                      : QRect(m_videoPlaceholder->mapTo(this, QPoint(0, 0)),
                                              m_videoPlaceholder->size());
    if (target != m_videoWidget->geometry())
        m_videoWidget->setGeometry(target);
    // N188：离屏目标按设备像素下推
    m_videoWidget->resizeSurface(m_videoWidget->size() * m_videoWidget->devicePixelRatioF());
    m_osd->reposition();
    m_cacheOsd->reposition();
    repositionFullscreenOverlays(); // N66：两条带几何与视频区对位同源（§三-3 挂载点并列）
}

// N162：撤掉未派发的同类事件再投一份，同一轮只留一个；不带几何数据，落位时现场读终态
void MainWindow::requestVideoGeometrySync() {
    QCoreApplication::removePostedEvents(this, kVideoGeometrySyncEvent);
    QCoreApplication::postEvent(this, new QEvent(kVideoGeometrySyncEvent));
}

// ---- N66：全屏浮窗控制栏与播放列表 ----

// N191：浮层形态的唯一判据。wid 嵌入下 alien 子控件画不过原生子窗，浮层须独立顶层；窗内
// 合成（OpenGL）下收进主窗做普通子件。只认视频面形态，三条 OpenGL 组合（Windows /
// XWayland / 原生 Wayland）同走子件；后端在事件线程启动前定案，此后不再变，现读即一致
bool MainWindow::overlaysAreChildWidgets() const { return !m_videoWidget->usesNativeWindow(); }

// 两个宿主浮窗按需创建：首次进全屏才构造，成员指针为 null 即未创建。控制栏带
// WindowDoesNotAcceptFocus（控件全 NoFocus 无须键盘）；播放列表不带——搜索框与列表
// 键盘导航需要激活窗口，点它成为活动窗口后快捷键经 Qt::Tool + parent 回落仍作用主窗
void MainWindow::ensureFullscreenOverlays() {
    if (m_controlOverlay)
        return;
    const bool childForm = overlaysAreChildWidgets();
    // bypassWm：是否走 override-redirect（仅 Linux 的 xcb 平台生效）
    const auto makeOverlay = [this, childForm](bool acceptFocus, bool bypassWm) {
        QWidget *w = nullptr;
        if (childForm) {
            // 子件形态：不设顶层窗口标志（WindowDoesNotAcceptFocus 在子件无意义，一并省去）。
            // 子件没有窗口底，宿主须自填主窗底色——三宿主的内容件一律透明透父，不填就
            // 直接露出铺满整窗的黑色视频面
            w = new QWidget(this);
            w->setAutoFillBackground(true);
        } else {
            Qt::WindowFlags flags = Qt::Tool | Qt::FramelessWindowHint;
            // N83：受管浮窗的几何按 strut 被约束（要给停靠面板让位），主窗因
            // _NET_WM_STATE_FULLSCREEN 豁免、浮窗没有，于是被顶起一条面板高、底边留空。
            // 控制栏须覆盖面板区域，故走 override-redirect：WM 不定框，setGeometry 直落，
            // 堆叠序靠 setOverlayShown 的 raise。播放列表不绕——它是自家模态对话框的宿主，
            // OR 窗恒在所有受管窗之上，WM 无力把对话框提上来。标志只在构造期给，此后不碰
            // 任何 flags（重建律：StaysOnTop 经 Qt 通道变更会重建平台窗口）
            // N196：该标志只对 xcb 受管会话有意义
            if (bypassWm && Platform::overlaysBypassWm())
                flags |= Qt::X11BypassWindowManagerHint;
            w = new QWidget(
                this, flags | (acceptFocus ? Qt::WindowFlags() : Qt::WindowDoesNotAcceptFocus));
        }
        w->setAttribute(Qt::WA_ShowWithoutActivating);
        auto *lay = new QVBoxLayout(w);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(0);
        lay->setSizeConstraint(QLayout::SetNoConstraint); // B12：几何不被内容 sizeHint 反推
        w->installEventFilter(this);                      // Leave 收起
        return w;
    };
    // N191：创建序列表（随后其热区条）→ 控制带 → 标题栏，控制带与标题栏须压在列表之上；
    // 二者分居顶底不交叠，相对次序无视觉意义。wid 顶层形态的叠放由 raise 维持，不受此序影响
    m_playlistOverlay = makeOverlay(true, /*bypassWm=*/false); // 回受管，换回堆叠与焦点
    // 左缘拖宽热区——宿主被面板子控件全覆盖、自身收不到鼠标事件，以宿主内手动几何的
    // 透明子条承载 6px 热区（按下即隐式鼠标 grab，拖出浮窗事件仍可达）
    m_fsResizeStrip = new QWidget(m_playlistOverlay);
    m_fsResizeStrip->setCursor(Qt::SizeHorCursor);
    m_fsResizeStrip->installEventFilter(this);
    m_controlOverlay = makeOverlay(false, /*bypassWm=*/true); // 啃屏底，绕开 WM
    // N156：标题栏浮窗——X11 侧与控制栏同走 bypass：贴顶须豁免面板 strut（受管即
    // 被顶下一条面板高，N83 同因），且本浮窗无键盘焦点需求（组件与按钮全 NoFocus）、
    // Floating 态无菜单按钮即无模态弹层，OR 恒在受管窗之上的代价可接受。
    // 装饰归系统的形态全屏标题栏归 AppKit，不建空宿主：唤出时只会得到一块空白（N139）
    if (!m_frameBackend->systemOwnsChrome())
        m_titleBarOverlay = makeOverlay(false, /*bypassWm=*/true); // 啃屏顶，绕开 WM
}

// §三-3：重挂收口。QLayout::addWidget 代办 setParent，但 Qt 契约的重挂隐式隐藏
// 必须由调用方显式恢复——重挂后控件自身保持 visible，显隐由宿主浮窗唯一控制
// （§二-2 "两浮窗均 Hidden" 的 Hidden 落在宿主上：宿主不 show，控件就不上屏）
void MainWindow::reparentIntoOverlay(QWidget *what, QWidget *host) {
    host->layout()->addWidget(what);
    what->setVisible(true);
    if (what == m_bottomBar && m_thumbs)
        m_thumbs->notifyLeft(); // N107 §2：滑条随带重挂，无事件按"已离开"处理
}

// §三-3：挂回原位——播放列表回 splitter（末位追加即索引 1，左 pane 恒在 0，
// 只恢复对象树形状，可见性由 §二-2 ④ 按窗口态真相恢复）；控制栏回左 pane 布局
// 末项（控制行窗口态常显，随挂回直接恢复）
void MainWindow::restoreOriginalParent(QWidget *what) {
    if (what == m_playlist) {
        m_splitter->addWidget(m_playlist);
        m_playlist->setVisible(false);
    } else if (what == m_titleBar) {
        // N156：标题栏挂回标题栏容器布局**首项**（菜单栏之前，顺序不可倒）
        static_cast<QBoxLayout *>(m_titleBarContainer->layout())->insertWidget(0, m_titleBar);
        m_titleBar->setVisible(true);
    } else {
        m_leftPane->layout()->addWidget(what);
        what->setVisible(true);
    }
    if (what == m_bottomBar && m_thumbs)
        m_thumbs->notifyLeft(); // N107 §2：滑条随带重挂，无事件按"已离开"处理
}

// §三-3：浮窗显隐唯一出口（§三-5 末条：显隐只经此，不在别处直接 setVisible/show）。
// 播放列表浮窗隐藏前把焦点交回基线，杜绝焦点滞留已隐藏窗口
void MainWindow::setOverlayShown(Overlay which, bool shown) {
    QWidget *overlay = which == Overlay::ControlBar ? m_controlOverlay
                       : which == Overlay::Playlist ? m_playlistOverlay
                                                    : m_titleBarOverlay;
    if (!overlay || overlay->isVisible() == shown)
        return;
    if (!shown && which == Overlay::Playlist) {
        if (auto *fw = QApplication::focusWidget(); fw && overlay->isAncestorOf(fw)) {
            resetFocusBaseline();
            activateWindow();
        }
    }
    overlay->setVisible(shown);
    // N107 §2：控制带浮窗收起即无事件的"已离开"——当场起宽限复核收掉缩略图
    if (!shown && which == Overlay::ControlBar && m_thumbs)
        m_thumbs->notifyLeft();
    if (shown)
        overlay->raise(); // §二-6：各浮窗 show 时自行 raise，互不干预对方 Z 序
}

// §三-4：按当前光标位置重评一次（滑条松手 / 拖宽松手 / 弹层关闭 / 对话框关闭共用）
void MainWindow::reevaluateOverlays() {
    if (fullscreen())
        evaluateOverlayVisibility(mapFromGlobal(QCursor::pos()));
}

// §二-4：边缘触发区分区判据的唯一实现，一次判定同时定三态、不可能双命中
// （N156：底 / 右 / 顶三带互斥，右上与右下两个角落为死区）。判定顺序先挂起后
// 互斥切换（§二-5：被挂起的浮窗不被另一条触发区的唤起动作顶掉）
void MainWindow::evaluateOverlayVisibility(const QPoint &clientPos) {
    if (!fullscreen() || !m_controlOverlay)
        return;
    // N157：透传开启即浮窗全程抑制，先于分区判据——永不显示，挂起评估无意义
    if (mouseForwardingActive()) {
        setOverlayShown(Overlay::TitleBar, false);
        setOverlayShown(Overlay::ControlBar, false);
        setOverlayShown(Overlay::Playlist, false);
        return;
    }
    const int W = width();
    const int H = height();
    const int t = kFullscreenEdgeTriggerWidth;
    const int h = m_bottomBarHeight;
    // N156 三带分区：顶带 [0, t) × 非右缘；右带右缘 × [t, H−h)；底带 [H−h, H) ×
    // 非右缘；x ≥ W−t 的上 / 下两个角落重划为死区（与 N66 右下死区同口径）
    const bool inTop = clientPos.y() < t && clientPos.x() < W - t;
    const bool inRight = clientPos.x() >= W - t && clientPos.y() >= t && clientPos.y() < H - h;
    const bool inBottom = clientPos.y() >= H - h && clientPos.x() < W - t;
    // §二-5 挂起条件：滑条按下挂起控制栏（收起会让用户看不见正在拖的目标）；拖宽
    // 进行中整个状态机挂起——光标随缘扫过底区不应意外唤出控制栏，播放列表同理不收；
    // 活动弹层三浮窗一并挂起（菜单项落在浮窗之外，光标移向菜单会先触发 Leave）。
    // 标题栏带无滑条无拖宽，只挂弹层
    const bool popup = QApplication::activePopupWidget() != nullptr;
    const bool holdControl = m_progressSlider->isSliderDown() || m_volumeSlider->isSliderDown() ||
                             popup || m_fsResizing ||
                             (m_thumbs && m_thumbs->isSessionActive()); // N107 §5②
    const bool holdPlaylist = m_fsResizing || popup;
    const bool holdTitle = popup;
    // §二-3 "光标停在浮窗内无限期保持显示"：已显示的浮窗以自身矩形保活（Leave 收起
    // 的等价判据），触发带只负责唤出——否则拖宽松手 / 弹层关闭等重评点会因光标不在
    // 触发带内而把浮窗误收起。保活兼作让位规则：光标已被某浮窗占住时，其它带在该
    // 位置不再唤出——三带 target 由单一表达式收口（先判标题栏、控制栏次之、播放
    // 列表收尾），同时最多一个浮窗可见
    // N191：保活比对按浮层形态换坐标源——子件形态下浮窗 geometry() 与入参同为父窗局域
    // 坐标；顶层形态是全局口径，须先把光标折成全局（混比在原点非 (0,0) 的屏上必错）
    const QPoint cursorPos = overlaysAreChildWidgets() ? clientPos : mapToGlobal(clientPos);
    const bool cursorOnControl =
        m_controlOverlay->isVisible() && m_controlOverlay->geometry().contains(cursorPos);
    const bool cursorOnPlaylist =
        m_playlistOverlay->isVisible() && m_playlistOverlay->geometry().contains(cursorPos);
    const bool cursorOnTitle = m_titleBarOverlay && m_titleBarOverlay->isVisible() &&
                               m_titleBarOverlay->geometry().contains(cursorPos);
    // 没有标题浮窗时顶部带不设标题目标：空宿主一唤出就是空白矩形（N139）
    const bool titleTarget =
        m_titleBarOverlay && ((inTop && !cursorOnControl && !cursorOnPlaylist) || cursorOnTitle);
    const bool controlTarget = (inBottom && !cursorOnPlaylist && !cursorOnTitle) || cursorOnControl;
    const bool playlistTarget =
        !controlTarget && !titleTarget && ((inRight && m_playlistVisibleTruth) || cursorOnPlaylist);
    if (!holdTitle)
        setOverlayShown(Overlay::TitleBar, titleTarget);
    if (!holdControl)
        setOverlayShown(Overlay::ControlBar, controlTarget);
    if (!holdPlaylist)
        setOverlayShown(Overlay::Playlist, playlistTarget);
}

// 浮窗坐标源按浮层形态分流：顶层形态取全局屏幕矩形（最大化态进全屏时客户区原点带帧
// 偏移）；子件形态取父窗局域矩形（全屏期即整窗）
void MainWindow::repositionFullscreenOverlays() {
    if (!fullscreen() || !m_controlOverlay)
        return;
    const bool childForm = overlaysAreChildWidgets();
    const QRect client = childForm ? rect() : screen()->geometry();
    const int h = m_bottomBarHeight;
    m_controlOverlay->setGeometry(QRect(client.left(), client.bottom() - h + 1, client.width(), h));
    // N156：标题栏浮窗贴顶满宽（高度取重挂时记录的 sizeHint，同 m_bottomBarHeight 记录法）
    if (m_titleBarOverlay && m_titleBarHeight > 0)
        m_titleBarOverlay->setGeometry(
            QRect(client.left(), client.top(), client.width(), m_titleBarHeight));
    if (m_playlistOverlay) {
        // 上限取客户区半宽但不得低于下限：小窗 → 全屏时请求发出时窗口还是小窗尺寸
        // （客户区 402 → 半宽 201 < 播放列表最小宽 220），钳制区间颠倒会命中 qBound
        // 断言；全屏 configure 到达后 requestVideoGeometrySync 会再摆一次
        const int maxW = qMax(m_playlist->minimumWidth(), client.width() / 2);
        const int w = qBound(m_playlist->minimumWidth(), m_fsPlaylistWidth, maxW);
        // 一律下发全屏高，不手算避让：播放列表浮窗在 xcb 是受管窗口，面板与任务栏的
        // strut 由 WM 自己钳（溢出部分被压回，观感上底边让出一条，代价可接受）；控制栏
        // 与标题栏走 override-redirect，不受该钳制，仍覆盖到屏幕边
        m_playlistOverlay->setGeometry(
            QRect(client.right() - w + 1, client.top(), w, client.height()));
        if (m_fsResizeStrip) { // 热区条随宿主高度走（手动几何，不进布局）
            m_fsResizeStrip->setGeometry(0, 0, kFullscreenResizeHotspotWidth,
                                         m_playlistOverlay->height());
            m_fsResizeStrip->raise(); // 面板重挂后可能盖住热区条，恒置顶兜底
        }
    }
}

// N119：比例动态段——无 QActionGroup 成员，勾选按 video-aspect-override 现读回填。
// 只认 double：读回的归一化十进制串不可用于比较（§三-3）；容差 0.01 内算同档（档间
// 最小间距 0.0722，容差远小于其半，至多命中一档）。不中档 → 全不勾、Custom 缀当前值；
// -1 / 0 废弃哨兵 → 全不勾、Custom 不带值。
// N123：条目改引用 ActionManager 主实例——不再当场新建、不再逐次连接（连接住
// connectActions，反复展开菜单不叠加），文案与注释的唯一来源随之前移到登记表
void MainWindow::buildAspectSection(QMenu &parent) {
    using AM = ActionManager;
    QMenu *aspectMenu = parent.addMenu(tr("Aspect Ratio"));
    // 主实例指针先取再挂：QMenu::addAction(QAction *) 无返回值
    QAction *original = m_actions->action(AM::Id::AspectOriginal);
    aspectMenu->addAction(original);
    for (const AspectPreset &p : kAspectPresets)
        aspectMenu->addAction(m_actions->action(p.id));
    QAction *custom = m_actions->action(AM::Id::AspectCustom);
    aspectMenu->addAction(custom);
    // 连接住 connectActions（N123）：装配只引用主实例，反复展开菜单不再叠加连接

    // 勾选回填（原 updateAspectCheckedStates 主体平移）
    const double v = m_controller->propertyDouble(QStringLiteral("video-aspect-override"), -2.0);
    QAction *checked = nullptr;
    QString customText;
    if (v == -2.0) {
        checked = original; // "no" 的哨兵，读回恒 -2（§三-3）
    } else if (v > 0.0) {
        for (const AspectPreset &p : kAspectPresets) {
            if (qAbs(v - p.value) <= 0.01) {
                checked = m_actions->action(p.id);
                break;
            }
        }
        // 基串取 menuText：displayText 返回的是注释，action()->text() 可能已是带值形态
        if (!checked)
            customText = m_actions->menuText(AM::Id::AspectCustom) + QStringLiteral(" (") +
                         QString::number(v) + QStringLiteral(")");
    }
    // v == -1.0 / 0.0 落到此处：全部不勾、自定义条目不带值
    original->setChecked(checked == original);
    for (const AspectPreset &p : kAspectPresets) {
        QAction *a = m_actions->action(p.id);
        a->setChecked(a == checked);
    }
    // 自定义档恒不勾：不中档时只把当前值缀在条目上（N110 口径），命中判据里没有它
    custom->setChecked(false);
    custom->setText(customText.isEmpty() ? m_actions->menuText(AM::Id::AspectCustom) : customText);
}

// N110：自定义画面比例输入（自定义档条目触发）。循环到合法或取消：非法 → 警告
// 一行说明合法写法，随即重弹同一输入框并预填刚才的输入；取消 / 空输入不改原值，
// 上一次的有效值保留。受理写法（trim 后）：w:h（两段各自为正的有限 double，分母
// > 0）与正 double，且须是紧凑串（内部含空白一律判非法，见函数体内注释）；统一
// 校验 0 < 比值 ≤ 10——上限与 mpv 数值域一致（§三-3 实测 10 受理、10.0001 拒收），
// 放行更大值会被 mpv 静默拒收成"校验通过、画面纹丝不动"的死区，10 同时挡住 e 记法
// 误输。校验通过写入 trim 后原样（不改写法、不归一化成 double），mpv 归一化收账，
// 写法不影响状态与勾选
void MainWindow::onCustomAspectRatio() {
    // 预填：当前值 > 0 交其十进制串；哨兵态（-2 / -1 / 0）为空
    const double v = m_controller->propertyDouble(QStringLiteral("video-aspect-override"), -2.0);
    QString prefill = v > 0.0 ? QString::number(v) : QString();
    while (true) {
        bool ok = false;
        const QString text = QInputDialog::getText(this, tr("Custom Aspect Ratio"),
                                                   tr("Aspect ratio (e.g. 16:9, 2.35:1 or 1.85):"),
                                                   QLineEdit::Normal, prefill, &ok);
        if (!ok || text.trimmed().isEmpty())
            return; // 取消 / 空输入：不改原值
        const QString trimmed = text.trimmed();
        bool valid = false;
        double ratio = 0.0;
        const qsizetype colon = trimmed.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            bool wOk = false, hOk = false;
            const double rw = trimmed.left(colon).toDouble(&wOk);
            const double rh = trimmed.mid(colon + 1).toDouble(&hOk);
            valid = wOk && hOk && qIsFinite(rw) && qIsFinite(rh) && rw > 0.0 && rh > 0.0;
            if (valid)
                ratio = rw / rh;
        } else {
            ratio = trimmed.toDouble(&valid);
            valid = valid && qIsFinite(ratio);
        }
        // 紧凑性把关：QString::toDouble 自带吞首尾空白，"16 : 9" 这类含内部空白的写法
        // 两段各自解析得通过，随后又原样写进 mpv——mpv 对它的宽容度未实测，一旦不容
        // 就正好落进上面要避开的"插件受理、mpv 静默拒收、画面纹丝不动"死区。故写值前
        // 先判非法（不动写入形态，只把受理面收到紧凑串）
        const bool compact =
            !std::any_of(trimmed.cbegin(), trimmed.cend(), [](QChar c) { return c.isSpace(); });
        if (compact && valid && ratio > 0.0 && ratio <= 10.0) {
            m_controller->setProperty(QStringLiteral("video-aspect-override"), trimmed);
            return;
        }
        QMessageBox::warning(this, tr("Invalid aspect ratio"),
                             tr("Enter a positive ratio up to 10, as w:h or a decimal "
                                "(e.g. 16:9 or 2.35)."));
        prefill = text; // 刚才的输入原样带回输入框
    }
}

// N121：尺寸事实的唯一 GUI 入口——权威 videoSizeChanged（事件线程排队）与
// on_preloaded 预估值（GUI 线程直连）共用。预估值可能略偏，权威值随后校正；
// 两路都只写既有状态机，不引入第二套适配语义
void MainWindow::applyVideoSize(int videoW, int videoH) {
    m_pendingVideoW = videoW;
    m_pendingVideoH = videoH;
    // N123：倍率启用态随尺寸事实刷新（先于形态分支早退，小窗 / 全屏同样成立）
    updateWindowScaleActions();
    const WindowPlacement cur = placement();
    if (cur == WindowPlacement::Mini) {
        // N68：小窗期换片就地适配（与全屏“退出再适配”不同——小窗本身就该跟着
        // 视频走，无须 refit 标志）。停止进 idle 与换片至无流的 (0,0) 推送不动作：
        // 维持小窗形态与当前尺寸不变（尺寸稳定性优先，进入时的 16:9 仅针对无流进场）
        if (videoW > 0 && videoH > 0)
            QTimer::singleShot(0, this, [this] { refitMiniToVideo(); });
        return;
    }
    if (cur == WindowPlacement::Fullscreen && videoW > 0 && videoH > 0)
        m_refitAfterFullscreen = true;
    else if (cur == WindowPlacement::Maximized && videoW > 0 && videoH > 0) {
        m_refitAfterMaximize = true;
        m_restoreRefitRect = restoredNormalRect();
    }
    adaptWindowSizeToVideo(videoW, videoH); // (0,0) 与全屏/最大化在入口内守卫，无动作
}

// N122：普通态视频区尺寸收口，N10 自适应与倍率命令共用；want 为目标视频区逻辑尺寸，
// 调用方须保证普通态且各维 > 0。低于 kVideoDefaultSize 按两维覆盖系数的较大者等比放大
// 到恰好覆盖（N114，保比无黑边），超出工作区视频域整窗等比缩回——上限须同时扣外框
// 装饰与客户区非视频域，只扣外框会撑破工作区；B16 迭代收敛与最小移动钳回沿用 N10。
// N219：进入时记外框整数中心，收敛后按中心落位再最小移动钳回（位置不在迭代期动）；
// 收敛读数取占位符（布局真值），视频区镜像已延后到合并落位（N162）
void MainWindow::resizeVideoAreaTo(const QSize &wantLogical) {
    const QRect work = screen()->availableGeometry();
    const QRect frameBefore = frameGeometry();
    const QPoint center(frameBefore.x() + frameBefore.width() / 2,
                        frameBefore.y() + frameBefore.height() / 2);
    QSize want = wantLogical;
    const QSize videoMin = kVideoDefaultSize;
    if (want.width() < videoMin.width() || want.height() < videoMin.height()) {
        const double s = qMax(double(videoMin.width()) / want.width(),
                              double(videoMin.height()) / want.height());
        want = QSize(qRound(want.width() * s), qRound(want.height() * s));
    }
    const QSize frameDelta = frameGeometry().size() - geometry().size();
    const QSize clientReserve = geometry().size() - m_videoPlaceholder->size();
    const QSize availVideo = work.size() - frameDelta - clientReserve;
    if (availVideo.width() > 0 && availVideo.height() > 0 &&
        (want.width() > availVideo.width() || want.height() > availVideo.height()))
        want.scale(availVideo, Qt::KeepAspectRatio);
    QSize target = size() + want - m_videoPlaceholder->size();
    QSize lastAchieved;
    for (int i = 0; i < 4; ++i) {
        resize(target);
        if (layout())
            layout()->activate(); // 同步落实子布局（含 splitter/播放列表重分布）
        const QSize achieved = m_videoPlaceholder->size();
        if (achieved == want || achieved == lastAchieved)
            break;
        lastAchieved = achieved;
        target = size() + want - achieved;
    }
    const QRect fr = frameGeometry();
    const QPoint tl = FrameMetrics::centeredFrameTopLeft(center, fr.size(), work);
    if (tl != fr.topLeft())
        move(tl);
}

// N10：普通态按当前视频自适应——视频域物理像素 1:1（逻辑尺寸 = 像素 ÷ DPR，高 DPI 下
// 不被系统缩放拉伸）；全屏 / 最大化 / 小窗 / 无视频轨不动作，入参为 N110 有效尺寸
void MainWindow::adaptWindowSizeToVideo(int videoW, int videoH) {
    // 小窗几何单源在形态请求与换片自适应，尺寸推送不得把它重排（N68）
    if (videoW <= 0 || videoH <= 0 || placement() != WindowPlacement::Normal)
        return;
    // 普通域几何命令：在途计划与残留快照一律作废。本路径可在任意时刻到达（不像形态编排
    // 只在发起栈内），没有计划而留着快照就说明它是上一轮没清干净的残留
    abandonPlacementPlan();
    const qreal dpr = devicePixelRatioF();
    resizeVideoAreaTo(QSize(qRound(videoW / dpr), qRound(videoH / dpr)));
}

// 最大化来源的普通尺寸快照：平台还原位优先（Windows 原生 rcNormal、xcb EWMH 回灌），
// 摆位无效时回落普通态布局真相（Wayland 不查被污染的 normalGeometry，位置在假空间无效）
QRect MainWindow::restoredNormalRect() const {
    if (!m_frameBackend->positionAuthoritative()) {
        if (m_normalLayout.clientSize.isValid())
            return QRect(QPoint(), m_normalLayout.clientSize);
        return QRect(QPoint(), size()); // 真相未就绪（首个落定帧前）的兜底
    }
    const QRect normal = m_frameBackend->normalPlacementRect();
    return normal.isNull() ? normalGeometry() : normal;
}

// X11 还原矩形分两拍抵达，中间帧发几何会被按旧位置钉住；等矩形回到快照再兑现。
// Windows 同步落定，一拍即兑现
void MainWindow::scheduleRestoreRefit() {
    QTimer::singleShot(0, this, [this] { tryRestoreRefit(); });
}

void MainWindow::tryRestoreRefit() {
    if (!m_restoreRefitRect)
        return;
    // N191：摆位无效的平台只比尺寸——位置活在假空间，比对位置恒不成立会把待办挂死
    if (m_frameBackend->geometrySettlesAsynchronously() &&
        (m_frameBackend->positionAuthoritative() ? QRect(pos(), size()) != *m_restoreRefitRect
                                                 : size() != m_restoreRefitRect->size()))
        return;
    m_restoreRefitRect.reset();
    adaptWindowSizeToVideo(m_pendingVideoW, m_pendingVideoH);
}

// N68：小窗期换片自适应（videoSizeChanged 经 singleShot(0) 触发，等几何落定后
// 就地调整）——保持当前视频区宽不变（N156 语义）、高按新比例重算，尺寸与位置
// 不回默认；§6 要求换片后整窗不越出工作区，故两路径同补钳回（越出屏外只在
// **用户拖动**时允许）
void MainWindow::refitMiniToVideo() {
    if (!mini() || m_pendingVideoW <= 0 || m_pendingVideoH <= 0)
        return;
    refitMiniToAspect();
    clampMiniIntoWorkArea();
}

// N156 小窗几何收口（保视频区宽调高）：视频区宽语义（当前客户区扣窗框），
// 高按视频比例（无流按 16:9）重算后经 miniClientSize 落客户区。幂等——尺寸已
// 合比时空转。只由换片自适应（refitMiniToVideo）触发，缩放与拖动的定框由
// WM_SIZING / 自驱动环路在各自域保比与钳制。越界钳回**不在**本函数：松手不得把
// 用户推到屏外的窗拽回（N68 第 8 条同一裁决），只有程序性场景按需另经
// clampMiniIntoWorkArea
void MainWindow::refitMiniToAspect() {
    if (!mini())
        return;
    // 视频宽 + 比的单点换算；写后登记外部定尺，保比观察基准随之作废
    const QSize client = FrameMetrics::miniClientSizeForVideoWidth(
        width() - FrameMetrics::miniFrameSize().width(), videoRatio());
    resize(client.width(), client.height());
    m_frameBackend->noteMiniResize(size());
}

// N68 外框越出工作区即按最小移动原则收回（越界多少移多少，未越界空转）。
// N156：无框后 frameGeometry() == geometry()，判据改读 geometry()；只由程序性
// 场景调用（换片自适应与倍率命令），用户拖动 / 松手不钳（第 8 条裁决）。
// 摆位无效的平台空转：位置主权在合成器
void MainWindow::clampMiniIntoWorkArea() {
    if (!mini())
        return;
    if (!m_frameBackend->positionAuthoritative())
        return; // 原生 Wayland：move 只改 Qt 假记账，钳回不生效
    const QRect gr = geometry();
    const QPoint tl = FrameMetrics::minimalMoveTopLeft(gr, screen()->availableGeometry());
    if (tl != gr.topLeft())
        move(tl); // 无框下 move 的客户区口径即外框口径
}

// N123：五档倍率的启用态只看"有没有有效视频"——快捷键与两个菜单渲染面因此读到同一
// 状态，不再依赖菜单是否展开。全屏态由描述表裁掉条目，命令入口的全屏 / 无视频早退
// 另行守卫（启用态不表达窗口形态）
void MainWindow::updateWindowScaleActions() {
    const bool hasVideo = m_pendingVideoW > 0 && m_pendingVideoH > 0;
    for (const WindowScale &s : kWindowScales)
        m_actions->action(s.id)->setEnabled(hasVideo);
}

// N122：窗口尺寸倍率命令——以视频有效尺寸为基准的一次性定态尺寸，不记忆、不置勾选；
// 无有效视频尺寸沿用 N10 早退。最大化先清 N40 还原重适配待办再撤最大化（否则还原
// 落地的重适配按 1x 盖掉本命令），尺寸排到还原几何落地后的下一轮事件循环。
// 属普通几何命令：发起前作废在途计划与残留快照；倍率待办收成 optional
void MainWindow::applyWindowScale(double factor) {
    const WindowPlacement cur = placement();
    if (cur == WindowPlacement::Fullscreen || m_pendingVideoW <= 0 || m_pendingVideoH <= 0)
        return;
    if (cur == WindowPlacement::Mini) {
        // 替代形态内的原地适配：只作废在途计划，不动 base 快照
        cancelPlacementPlan();
        applyMiniWindowScale(factor);
        return;
    }
    // 普通域几何命令：作废在途计划并清残留快照
    abandonPlacementPlan();
    const qreal dpr = devicePixelRatioF();
    const QSize want(qRound(m_pendingVideoW * factor / dpr),
                     qRound(m_pendingVideoH * factor / dpr));
    if (cur == WindowPlacement::Maximized) {
        m_refitAfterMaximize = false;
        // 撤最大化经状态请求 + 倍率定尺挂待办：撤状态的 configure 会踩同拍几何，
        // 等首个普通态落定拍再定尺；倍率写本身就是普通尺寸的落定写，不另经计划修复
        m_pendingScaleWant = want;
        m_placementState.setCurrentNonAlternate(WindowPlacement::Normal);
        applyFrame();
        applyPlacementSideEffects();
        showNormal();
        return;
    }
    resizeVideoAreaTo(want);
}

// N122：倍率的小窗路径——视频区宽语义（N156），宽按有效宽乘倍率、低于
// miniMinWidth 覆盖放大到恰好覆盖（不套 N114 普通态下限，否则 0.25x 被抬回大窗
// 尺寸），高恒由宽反推保比，故下限只需钳宽。工作区上限优先于下限（上限在视频域：
// 工作区扣 miniFrameSize）：紧维钳上限、另维反推（同 WM_SIZING 手法）。
// 退出小窗按 base 快照恢复
void MainWindow::applyMiniWindowScale(double factor) {
    const qreal dpr = devicePixelRatioF();
    const double ratio = videoRatio();
    int videoW = qRound(m_pendingVideoW * factor / dpr);
    if (videoW < App::miniMinWidth())
        videoW = App::miniMinWidth();
    int videoH = qRound(videoW / ratio);
    const QRect work = screen()->availableGeometry();
    const QSize availVideo = work.size() - FrameMetrics::miniFrameSize();
    if (availVideo.width() > 0 && availVideo.height() > 0 &&
        (videoW > availVideo.width() || videoH > availVideo.height())) {
        const double sW = double(availVideo.width()) / videoW;
        const double sH = double(availVideo.height()) / videoH;
        if (sW <= sH) { // 宽是紧维：钳宽反推高
            videoW = availVideo.width();
            videoH = qRound(videoW / ratio);
        } else { // 高是紧维：钳高反推宽
            videoH = availVideo.height();
            videoW = qRound(videoH * ratio);
        }
    }
    const QSize client = FrameMetrics::miniClientSize(QSize(videoW, videoH));
    resize(client.width(), client.height());
    m_frameBackend->noteMiniResize(size()); // 外部程序性定尺：保比观察基准作废
    clampMiniIntoWorkArea();
}

// 不切 flags：窗口恒可见、句柄稳定；withdraw 会使状态请求无人受理。
// 两形态动作各剩一行转投，编排在 requestAlternatePlacement
void MainWindow::toggleFullscreen() { requestAlternatePlacement(WindowPlacement::Fullscreen); }

// 迷你壳原地生效，窗口恒可见、句柄稳定。同上转投
void MainWindow::toggleMini() { requestAlternatePlacement(WindowPlacement::Mini); }

// 替代形态单一入口：请求发出即更新产品形态，平台几何的异步落定由在途计划表达。
// UI 主体先行（先收 UI 与布局、后状态与几何），壳 / 状态 / 几何只经计划在后端推进。
void MainWindow::requestAlternatePlacement(WindowPlacement target) {
    if (!isAlternatePlacement(target))
        return;
    // 计划替换：新请求直接作废旧计划（代次递增），不排队不等待；旧计划若是尚未完成的
    // Leave，其 base 快照要留给本次 Enter 复用，故只作废计划、不清快照
    cancelPlacementPlan();
    const WindowPlacement from = placement();
    // 快照必须在形态翻转前采集：collectBaseSnapshot 读 placement() 与现几何，planAlternate
    // 一旦把 current 置成目标，采到的 base 就是目标自己、退路自指。已有快照（未落定的
    // Leave 之后重进）由 acceptEnterSnapshot 拒绝，这份候选值随之丢弃
    std::optional<BaseSnapshot> enterSnapshot;
    if (!isAlternatePlacement(from))
        enterSnapshot = collectBaseSnapshot();
    const std::optional<AlternateTransition> transition = m_placementState.planAlternate(target);
    if (!transition)
        return;               // 非法目标（状态对象再兜一道）
    stampPlacementCooldown(); // 起算回灌吸收窗（只约束镜像分派入口，不约束用户请求）
    if (*transition == AlternateTransition::Enter || *transition == AlternateTransition::Switch) {
        // 重适配链不混入替代形态计划：进入与互切清两个 refit 标志，悬着的还原重适配
        // 与倍率待办一并作废
        m_refitAfterFullscreen = false;
        m_refitAfterMaximize = false;
        m_restoreRefitRect.reset();
        m_pendingScaleWant.reset();
        m_paneRestore.reset(); // 又进了替代形态：上一次退场的分栏待办作废
    }
    if (*transition == AlternateTransition::Enter) {
        if (enterSnapshot)
            m_placementState.acceptEnterSnapshot(*enterSnapshot);
        if (target == WindowPlacement::Fullscreen)
            enterFullscreenBody();
        else
            enterMiniBody();
    } else if (*transition == AlternateTransition::Leave) {
        if (from == WindowPlacement::Fullscreen) {
            leaveFullscreenBody();
            restoreNormalBody();
            // 重适配移交：全屏期内换片则按去向挂待办——最大化去向交给还原最大化那一步
            // 兑现，普通去向等还原矩形落定；矩形取 base 快照，不现读覆盖态几何
            if (m_refitAfterFullscreen) {
                m_refitAfterFullscreen = false;
                const auto &snap = m_placementState.snapshot();
                m_restoreRefitRect = snap ? snap->baseRect : geometry();
                if (placement() == WindowPlacement::Maximized)
                    m_refitAfterMaximize = true;
                else
                    scheduleRestoreRefit();
            }
        } else {
            leaveMiniBody();
            restoreNormalBody();
            // 小窗期置顶是形态强制的，离开即撤（普通 / 最大化态不承接小窗的 TOPMOST）；
            // 先效果后属性，外部 ontop 由镜像回填归正
            m_frameBackend->applyTopmost(false);
            m_controller->setProperty(QStringLiteral("ontop"), false);
        }
    } else { // Switch：最小过渡，不叠恢复语义（互切中间无面板往返、无布局冲刷）
        if (from == WindowPlacement::Mini) {
            enterFullscreenBody(); // 小窗 → 全屏只进全屏段（占位符最小尺寸的恢复归恢复段）
        } else {
            leaveFullscreenBody(); // 浮窗挂回，小窗自绘框要对象树归位
            enterMiniBody();       // 面板本就隐藏，无“恢复再收起”的往返
        }
    }
    finishGesture();             // 跨形态残留清理：拖拽中进 / 切不留残环
    applyFrame();                // 形态已更新，边框与标题栏模式按新形态重算
    applyPlacementSideEffects(); // 勾选 / 镜像 / OSD / 光标 / 置顶 / 菜单单点重算
    // to 取产品真相（Leave 时即快照 base）：请求参数在 Leave 时仍是那个替代形态，
    // 不能拿它当目的地
    startPlacementPlan(from, placement());
}

// 进入替代形态时的唯一快照采集点（复用规则在 WindowPlacementState）。只记退路与 mpv
// 状态：分栏归普通态布局真相，替代形态期间它被守卫冻结
BaseSnapshot MainWindow::collectBaseSnapshot() const {
    BaseSnapshot snap;
    snap.base = placement(); // Enter 前的 Normal / Maximized
    snap.baseRect = snap.base == WindowPlacement::Maximized ? restoredNormalRect() : geometry();
    snap.zoom = m_controller->propertyDouble(QStringLiteral("video-zoom"), 0.0);
    snap.panX = m_controller->propertyDouble(QStringLiteral("video-pan-x"), 0.0);
    snap.panY = m_controller->propertyDouble(QStringLiteral("video-pan-y"), 0.0);
    return snap;
}

// 进全屏 UI 主体：浮层创建与三宿主重挂、宽度记忆；zoom/pan 先归零（快照已存，
// 互切进来时本就为零）
void MainWindow::enterFullscreenBody() {
    m_navigatorAction->setEnabled(false);
    if (m_navigator)
        m_navigator->hide();
    destroySubtitleBrowser();
    m_subtitleBrowserAction->setEnabled(false);
    m_controller->setProperty(QStringLiteral("video-zoom"), 0.0);
    m_controller->setProperty(QStringLiteral("video-pan-x"), 0.0);
    m_controller->setProperty(QStringLiteral("video-pan-y"), 0.0);
    // 主窗落定后装配浮窗（含 N156 第三宿主标题栏）——重挂标题栏 / 控制栏 / 播放列表、
    // 记高度与全屏宽度初值、定几何；浮窗恒 Hidden 进全屏
    ensureFullscreenOverlays();
    // 自绘标题带随全屏浮出；装饰归系统的形态没有这一宿主
    if (m_titleBarOverlay) {
        reparentIntoOverlay(m_titleBar, m_titleBarOverlay);
        m_titleBarHeight = qMax(1, m_titleBar->sizeHint().height());
    }
    reparentIntoOverlay(m_bottomBar, m_controlOverlay);
    reparentIntoOverlay(m_playlist, m_playlistOverlay);            // 面板同批重挂
    m_bottomBarHeight = qMax(1, m_bottomBar->sizeHint().height()); // 记录时钳位，判据与几何同源
    if (m_fsPlaylistWidth <= 0) // 首次取普通态布局真相的列表宽，未定用默认值
        m_fsPlaylistWidth =
            m_normalLayout.playlistWidth > 0 ? m_normalLayout.playlistWidth : kPlaylistDefaultWidth;
    repositionFullscreenOverlays();
    requestVideoGeometrySync();
}

// 退全屏 UI 主体：先收浮窗、把控件挂回原位（对象树形状恢复，可见性恢复在恢复段）。
// 动作的 enable 恢复也在此，恢复段不重复
void MainWindow::leaveFullscreenBody() {
    setOverlayShown(Overlay::ControlBar, false);
    setOverlayShown(Overlay::Playlist, false);
    setOverlayShown(Overlay::TitleBar, false); // N156：第三浮窗同批收，否则常驻屏顶
    restoreOriginalParent(m_bottomBar);
    restoreOriginalParent(m_playlist);
    // 自绘条挂回容器布局首项（菜单栏之前，顺序不可倒）；装饰归系统的形态没有重挂
    if (m_titleBarOverlay)
        restoreOriginalParent(m_titleBar);
}

// 进小窗 UI 主体：隐藏面板、占位符最小尺寸放宽（恢复在恢复段）。布局冲刷须趁可见，
// 隐藏态下 activate 被推迟，旧最小尺寸会钳走目标几何
void MainWindow::enterMiniBody() {
    m_bottomBar->hide();
    m_playlist->hide(); // 面板可见性真相不动，退出按真相恢复
    m_navigatorAction->setEnabled(false);
    if (m_navigator)
        m_navigator->hide();
    destroySubtitleBrowser();
    m_subtitleBrowserAction->setEnabled(false);
    m_controller->setProperty(QStringLiteral("video-zoom"), 0.0);
    m_controller->setProperty(QStringLiteral("video-pan-x"), 0.0);
    m_controller->setProperty(QStringLiteral("video-pan-y"), 0.0);
    // 占位符最小尺寸放宽（kVideoDefaultSize 会把 400px 视频宽钳住），退出恢复
    m_videoPlaceholder->setMinimumSize(QSize(0, 0));
    // N157：mini 下门控恒假，清透传残留——按住态无人释放，OSC 会卡在拖拽态
    if (m_forwardMouseEvents)
        clearForwardedMouseState();
    m_frameBackend->clearDragAnchors();
    applyFrame(); // 标题栏先行切 Mini 模式（改标题栏高度即改布局最小值），冲刷必须在它之后
    settleLayoutNow(m_videoPlaceholder);
}

// 退小窗 UI 主体：可见性恢复与布局收口在前，状态与几何在后（由计划承载）
void MainWindow::leaveMiniBody() {
    // 占位符最小尺寸恢复（普通态下限回归 kVideoDefaultSize）
    m_videoPlaceholder->setMinimumSize(kVideoDefaultSize);
    applyFrame(); // 标题栏先行回 Normal 模式（N156：模式切换在布局冲刷之前）
    m_bottomBar->show();
    m_playlist->setVisible(m_playlistVisibleTruth);
    // 隐藏态下 QLayout::activate() 与 LayoutRequest 一律被 Qt 推迟（实测），须趁
    // 窗口可见把布局收口，随后的恢复才不被旧最小尺寸整块钳走（N125 同源）
    settleLayoutNow(m_playlist);
}

// 焦点基线出口。让位期必须清空：键盘归属判据与输入法回退都以空焦点为前提。其余时候
// 把焦点交给视频区——该顶层 focus_child 是激活兜底唯一能兑现的东西
void MainWindow::resetFocusBaseline() {
    if (m_inputYielded || !m_videoWidget || !m_videoWidget->isVisible()) {
        if (auto *fw = QApplication::focusWidget())
            fw->clearFocus(); // 视频区不可用时退回清焦
        return;
    }
    if (QApplication::focusWidget() == m_videoWidget)
        return;
    m_videoWidget->setFocus(Qt::OtherFocusReason);
}

// 恢复段：回 base 的收口（面板可见性、左栏宽、占位符最小尺寸、导航器与字幕浏览器、
// 焦点、zoom 回写）；幂等
void MainWindow::restoreNormalBody() {
    m_navigatorAction->setEnabled(true);
    m_subtitleBrowserAction->setEnabled(true);
    if (m_navigator) { // 非 null ⟹ 必为被隐藏的替代形态前可见面板
        m_navigator->show();
        repositionNavigator();
    }
    // zoom/pan 快照回写（替代形态期间恒为零，此处恢复进形态前的值）
    if (const auto &snap = m_placementState.snapshot()) {
        m_controller->setProperty(QStringLiteral("video-zoom"), snap->zoom);
        m_controller->setProperty(QStringLiteral("video-pan-x"), snap->panX);
        m_controller->setProperty(QStringLiteral("video-pan-y"), snap->panY);
    }
    m_playlist->setVisible(m_playlistVisibleTruth);
    // 分栏待重排：退替代形态后窗口还没回 base 宽度，先挂着，到位那一拍再落。所有平台都挂：
    // 普通目的地与 N156 补宽幂等共存；最大化目的地只有它能恢复（请求拍仍最大化，补宽改
    // 不了几何，列表已被全屏期的重挂压窄）
    if (m_playlist->isVisible() && m_normalLayout.playlistWidth > 0 &&
        m_normalLayout.clientSize.isValid())
        m_paneRestore =
            PaneRestore{m_normalLayout.playlistWidth, m_normalLayout.clientSize.width()};
    // N156：浮窗重挂会让 splitter 重新分配左右 pane，只在不按退出前几何还原的平台补宽
    if (Platform::paneWidthNeedsRefill() && m_playlistVisibleTruth &&
        placement() == WindowPlacement::Normal && m_normalLayout.clientSize.isValid()) {
        const int playlistW =
            m_normalLayout.playlistWidth > 0 ? m_normalLayout.playlistWidth : kPlaylistDefaultWidth;
        applyPlaylistGeometry(true,
                              derivedLeftPaneWidth(m_normalLayout.clientSize.width(), playlistW));
    }
    // 激活指派晚于显示序列，预置基线抢在指派前
    resetFocusBaseline();
    requestVideoGeometrySync();
}

// 动作勾选、mpv 镜像、OSD 与光标抑制、置顶与菜单显隐按当前形态单点重算
void MainWindow::applyPlacementSideEffects() {
    const bool inFs = fullscreen();
    const bool inMini = mini();
    {
        QSignalBlocker blocker(m_fullscreenAction); // 防循环触发 requestAlternatePlacement
        m_fullscreenAction->setChecked(inFs);
    }
    {
        QSignalBlocker blocker(m_miniAction);
        m_miniAction->setChecked(inMini);
    }
    // N88/N161：镜像值按窗口真实状态定义（铁律：真相已更新后才写，回灌等值吸收）
    m_controller->setProperty(QStringLiteral("fullscreen"), inFs);
    m_controller->setProperty(QString::fromLatin1(App::miniWindowProperty), inMini);
    // 置顶随形态收口：全屏恒撤、迷你在支持的平台上置顶、普通 / 最大化不动（外部置顶
    // 不推翻）；先效果后属性
    if (inFs) {
        m_frameBackend->applyTopmost(false);
        m_controller->setProperty(QStringLiteral("ontop"), false);
    } else if (inMini) {
        const bool topmost = m_frameBackend->supportsTopmost();
        m_frameBackend->applyTopmost(topmost);
        m_controller->setProperty(QStringLiteral("ontop"), topmost);
    }
    // N68/N113/N153：小窗进出同一收口喂 OSD 与光标行为机——抑制期消息照收照丢、不补显
    m_osd->setSuppressed(inMini);
    m_cacheOsd->setSuppressed(inMini);
    m_cursorHider->setMini(inMini);
    applyMenuBarVisibility();
}

// 只作废在途计划：代次递增，旧计划的任何结果此后都不会收口。不动 base 快照——形态
// 请求的旧计划若是未完成的 Leave，其快照要留给本次 Enter 复用
void MainWindow::cancelPlacementPlan() {
    if (!m_plan)
        return; // 无在途计划即无从作废（代次由发起方 startPlacementPlan 自增）
    ++m_planGeneration;
    m_plan.reset();
}

// 作废在途计划并清残留 base 快照（普通域几何命令专用）：不清的话，旧离开计划落定时会
// 把新几何写回旧矩形。无在途计划即空转——形态请求编排里的普通几何写（恢复段补宽）落在
// Leave 计划发起之前，那份快照正是本次退路的唯一凭据
void MainWindow::abandonPlacementPlan() {
    if (!m_plan)
        return;
    cancelPlacementPlan();
    m_placementState.completeLeave();
}

// 自上次被接受的形态切换起 100ms 内为真：只用来吸收 mpv 镜像回灌（回灌与外部快输入在
// 事件面同形），用户请求不经此判据
bool MainWindow::placementEchoSuppressed() const {
    return m_placementCooldown.isValid() && m_placementCooldown.elapsed() < kPlacementCooldownMs;
}

void MainWindow::stampPlacementCooldown() { m_placementCooldown.start(); }

// 创建计划并执行首拍（首拍不经落定判据；同步平台后端一拍完成全序列）。替代形态域的普通
// 矩形必须取快照 baseRect，不得现读几何——替代形态中的 geometry 是覆盖态矩形，记进
// rcNormal 即污染还原记忆；退出目的地即 to（主窗按 base 真相置值），计划里不另存
void MainWindow::startPlacementPlan(WindowPlacement from, WindowPlacement to) {
    PlacementPlan plan;
    plan.generation = ++m_planGeneration;
    plan.from = from;
    plan.to = to;
    const auto &snap = m_placementState.snapshot();
    if (isAlternatePlacement(from) || isAlternatePlacement(to))
        plan.normalRect = snap ? snap->baseRect : restoredNormalRect(); // Enter / Switch / Leave
    else
        plan.normalRect = to == WindowPlacement::Normal ? restoredNormalRect() : geometry();
    m_plan = plan;
    if (m_advancingPlan) {
        // 推进中的执行器仍持旧计划引用；新计划延到队列补跑，此时 steps 为空会照常取表
        QMetaObject::invokeMethod(this, &MainWindow::runPlacementStep, Qt::QueuedConnection);
        return;
    }
    runPlacementStep(); // 首拍：发请求（Windows 全序列一拍收口）
}

// 计划推进的单步执行（首拍与事件泵共用）：重入护栏挡原语同步派发的事件回声；推进
// 期间被替换的计划不收口；Leave 计划完成才清 base 快照。AwaitSettle 只发生在异步
// 平台，后续由自发事件驱动
void MainWindow::runPlacementStep() {
    if (!m_plan || m_advancingPlan)
        return;
    m_advancingPlan = true;
    const quint64 generation = m_plan->generation;
    const bool leave = isAlternatePlacement(m_plan->from) && !isAlternatePlacement(m_plan->to);
    const PlanStep step = m_frameBackend->advancePlacement(*m_plan);
    m_advancingPlan = false;
    // mac 的 Space 过渡是阻塞式：窗口态事件全在嵌套循环里到达（被推进中护栏丢），
    // 壳样式也在这之后才被 Qt 按窗口标志重写，补落只能压在这一拍收口处
    m_frameBackend->refreshPlacementShell();
    if (!m_plan || m_plan->generation != generation)
        return; // 旧计划不得收口新计划
    // 真发出最大化请求时清"已见几何事件"：此前抵达的是覆盖帧还原配置，写入会被放大按
    // 比例折算；直发期请求被 Qt 同值短路，不置位
    if (m_plan->maximizeRequested) {
        m_plan->maximizeRequested = false;
        if (m_paneRestore)
            m_paneRestore->sawGeometry = false;
    }
    if (step == PlanStep::Done) {
        if (leave) {
            m_placementState.completeLeave();
            // 同步落定平台计划完成即配置已到，视作已见几何事件（全屏 → 最大化可能没有
            // 几何事件，如任务栏自动隐藏时两态同尺寸）
            if (m_paneRestore && !m_frameBackend->geometrySettlesAsynchronously())
                m_paneRestore->sawGeometry = true;
        }
        m_plan.reset();
        // 计划完成拍补排一次兑现：状态先于配置抵达时 Done 拍之后可能再无几何事件
        if (m_paneRestore)
            QMetaObject::invokeMethod(this, &MainWindow::applyPendingPaneRestore,
                                      Qt::QueuedConnection);
    }
}

// 事件驱动的落定推进：先过后端判据（异步阶段不得同帧写几何），再执行单步。返回是否
// 兑现（消费了本拍事件）
bool MainWindow::pumpPlacementPlan(bool spontaneous) {
    if (!m_plan || m_advancingPlan)
        return false;
    if (!m_frameBackend->placementReadyToAdvance(*m_plan, spontaneous))
        return false;
    runPlacementStep();
    return true;
}

bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    if (m_frameBackend && m_frameBackend->handleMessage(message, result))
        return true;
    return QMainWindow::nativeEvent(eventType, message, result);
}

// 单击定时器超时：确非双击，执行 press 记下的动作意图（N113：press 不碰 mpv）。
// InTrackToggle：仅当此刻仍在播放条目上下文才互切——窗口期内文件播完或被停止的，
// "暂停"意图已失效，什么都不做（否则会走停止态开播路径意外重新开播）；窗口期内
// pause 被别的路径翻转的，照旧再切一次（与空格 / 按钮的互切同形，不为此加守卫）。
// StoppedStart：停止态开播；窗口期内已被起播则等价"再切一次"
void MainWindow::onVideoClickTimeout() {
    if (m_clickAction == ClickAction::None)
        return;
    const ClickAction action = m_clickAction;
    m_clickAction = ClickAction::None;
    switch (action) {
    case ClickAction::InTrackToggle:
        if (m_playlistPos >= 0)
            togglePause();
        break;
    case ClickAction::StoppedStart:
        togglePause();
        break;
    case ClickAction::None:
        break;
    }
}

// N90：ShortcutOverride 否决在控件链侧的兜底。实测（Windows 与 X11 同）让位期的征询一律被
// 外层的 windowHandle 过滤器收下并 return true，到不了本覆写——它只在过滤器缺位的瞬间生效
// （N156 起句柄终身稳定、无重建缺位期，本覆写留作幂等兜底）。
// 判据同出 yieldOwnsKeyboard，接受即跳过本次 shortcut 匹配、键照常投递；忽略则快捷键照常触发
bool MainWindow::event(QEvent *event) {
    // N162：合并落位事件的派发点，事件循环取回控制权后才执行
    if (event->type() == kVideoGeometrySyncEvent) {
        syncVideoGeometry();
        reflowControlBarButtons(); // N168：显隐重算的唯一触发点
        return true;
    }
    if (event->type() == QEvent::ShortcutOverride && yieldOwnsKeyboard()) {
        event->accept();
        return true;
    }
    return QMainWindow::event(event);
}

// 占位符几何跟随 + 视频区单击 / 双击分流（N3）+ 右键菜单（N119）。
// Release 不处理；右键走 ContextMenu 分支，不进这套按压 / 双击计时。
// N66：本过滤器只服务本类对象级安装（视频区 / 占位符 / 滑条 / 浮窗 / 热区条）；
// app 级的弹层关闭观察由独立的 PopupCloseWatch 承载，不经此函数（§三-4）
bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    // N90：让位期的窗口级拦截。Qt6 的 shortcut 匹配先于键事件投递，否决它的唯一先手是接受
    // 平台的 ShortcutOverride 征询（接受即跳过匹配、键照常按普通键投递）——实测两平台这条
    // 征询都走到本过滤器，故外层一并收下并 return true；KeyPress 截断分支承接被否决后投递
    // 的键与匹配幸存键（Tab 仍须拦在焦点导航之前）。焦点落在子控件时两分支都放行，键盘归属
    // 交回插件快捷键与控件的常规派发——预期行为，复位手段是任一焦点基线调用
    if (watched == windowHandle()) {
        if (yieldOwnsKeyboard()) {
            if (event->type() == QEvent::ShortcutOverride) {
                event->accept();
                return true;
            }
            if (event->type() == QEvent::KeyPress) {
                // 全键截断：取到名即转发；取名落空者（纯修饰键按下、IME 组合期、
                // 不可映射键）同样吞掉——否则 Alt 单独按下会激活菜单栏、空名键继续
                // 走后续派发，截断不彻底
                forwardKeyToMpv(static_cast<QKeyEvent *>(event));
                return true;
            }
        }
        return false;
    }

    // 菜单栏按下即把焦点归回基线（方向键回全局音量），但不吞事件，菜单照常打开；
    // 弹层是独立 popup，不进主窗焦点链，按下瞬间复位即可
    if (watched == m_menuBar) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton)
                resetFocusBaseline();
        }
        return false;
    }

    if (watched == m_fsResizeStrip) {
        // N66 §二-8：列表浮窗左缘拖宽——按下后改宿主矩形（面板自身不动、不改视频区
        // 几何），钳制在面板 minimumWidth 与客户区宽 50% 之间；拖动期间 m_fsResizing
        // 即挂起条件（§二-5），松手按当前光标位置重评定态
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton)
                break;
            m_fsResizing = true;
            m_fsResizeStartX = me->globalPosition().toPoint().x();
            m_fsResizeStartWidth = m_playlistOverlay->width();
            return true;
        }
        case QEvent::MouseMove:
            if (m_fsResizing) {
                // 浮窗右缘锚定，宽度 = 起点宽 − dx：光标左移（dx<0）左缘随之左移即
                // 增宽，右移即缩窄
                const int dx = static_cast<QMouseEvent *>(event)->globalPosition().toPoint().x() -
                               m_fsResizeStartX;
                m_fsPlaylistWidth =
                    qBound(m_playlist->minimumWidth(), m_fsResizeStartWidth - dx, width() / 2);
                repositionFullscreenOverlays();
                return true;
            }
            break;
        case QEvent::MouseButtonRelease:
            if (m_fsResizing) {
                m_fsResizing = false;
                reevaluateOverlays();
                return true;
            }
            break;
        default:
            break;
        }
    }
    if (watched == m_controlOverlay || watched == m_playlistOverlay) {
        // N66 §三-4：浮窗 Leave → 按当前光标重评一次。挂起与保活判据的唯一实现在
        // evaluateOverlayVisibility（§三-3），此处不重复——光标已离开浮窗，保活
        // 分支自然为假即收起；"离开控制栏甩进右缘带"的切换也由同一处收口
        if (event->type() == QEvent::Leave && fullscreen())
            reevaluateOverlays();
    } else if (watched == m_videoPlaceholder) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Move)
            requestVideoGeometrySync();
    } else if (watched == m_videoWidget) {
        switch (event->type()) {
        // N97：视频区拖放三类。一律消费（return true）——Qt 的父链传播看的是
        // isAccepted()，不受理又不消费，事件就沿控件链上溯到主窗
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::Drop:
            return handleVideoDropEvent(static_cast<QDropEvent *>(event));
        case QEvent::Wheel:
            // N157：透传开启交 mpv（位置先行），否则音量步进
            if (mouseForwardingActive())
                return forwardWheel(static_cast<QWheelEvent *>(event));
            // N5：播放区滚轮调音量（上滚增大）
            changeVolume(static_cast<QWheelEvent *>(event)->angleDelta().y() > 0
                             ? m_volumeWheelStep
                             : -m_volumeWheelStep);
            return true;
        case QEvent::ContextMenu: {
            // N119：右键抬起时由平台层投递本事件，不必自判左右键；焦点复位与弹层收口在
            // showVideoContextMenu。键盘唤出不在本方案（非目标），命中即放行
            auto *ce = static_cast<QContextMenuEvent *>(event);
            if (ce->reason() == QContextMenuEvent::Keyboard)
                break;
            // N157：透传开启吞掉本事件，右键归 mpv；补投键事件会双开菜单
            if (mouseForwardingActive())
                return true;
            showVideoContextMenu(ce->globalPos());
            return true;
        }
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick: {
            // N157：门控判在前（全按钮转发，表外按钮由取名落空跳过）
            if (mouseForwardingActive()) {
                const auto *me = static_cast<const QMouseEvent *>(event);
                // 早退前先归回基线，否则方向键仍落在播放列表
                resetFocusBaseline();
                // mpv 原生输入面自己收得到右键，代投会双开菜单
                if (me->button() == Qt::RightButton && m_videoWidget->voOwnsInputSurface())
                    return true;
                forwardMouseButton(me, true);
                return true;
            }
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton)
                break; // 右键不进这套按压 / 双击计时（菜单归 ContextMenu 分支）
            // 点击画面即离开列表焦点，方向键回全局音量
            resetFocusBaseline();
            if (event->type() == QEvent::MouseButtonDblClick) {
                m_clickTimer->stop();
                m_clickAction = ClickAction::None;
                toggleFullscreen();
                break;
            }
            // "定时器未活跃"守卫：双击间隔内带位移的第二 press 不重启流程
            if (m_clickTimer->isActive())
                break;
            // 入口无条件复位动作意图：状态只在单轮 press→(双击|超时)
            // 生命周期内存活，杜绝上轮残留泄漏进本轮。
            // press 不碰 mpv（N113）：意图按缓存 m_playlistPos 记账（零 mpv 调用），
            // 动作一律等满双击间隔由超时收口
            m_clickAction =
                m_playlistPos < 0 ? ClickAction::StoppedStart : ClickAction::InTrackToggle;
            m_clickTimer->start(QApplication::doubleClickInterval());
            break;
        }
        case QEvent::MouseButtonRelease:
            // N157：透传开启转发抬起并按需释放 grab；关闭态不处理（落默认）
            if (mouseForwardingActive()) {
                const auto *me = static_cast<const QMouseEvent *>(event);
                if (me->button() == Qt::RightButton && m_videoWidget->voOwnsInputSurface())
                    return true; // 按下未代投，抬起也不投
                forwardMouseButton(me, false);
                return true;
            }
            break;
        default:
            break;
        }
    } else if (watched == m_progressSlider) {
        // N8 Part3：tooltip 跟随鼠标显示所指进度；拖动期持续刷新防自动隐藏。
        // 停止态控件已禁用收不到鼠标事件，天然不显示。
        // 逐事件直发已被实测否定：MouseMove 按鼠标事件率到达，而 tooltip 文本逐像素
        // 就变（hh:mm:ss 只到秒，长片源 1px ≈ 数秒），Qt 的"文本未变即复用"形同虚设
        // ——每个事件都演变成一次顶层 tooltip 窗的重排 + 重定位 + 暴露区重绘，悬停即
        // 吃满单核（注释掉 showText 立即回落）。故 move 只记最后位置，由单次定时器
        // 合并后算一次；ToolTip 事件稀有，直通同一出口
        switch (event->type()) {
        case QEvent::ToolTip: {
            m_seekTipGlobal = static_cast<QHelpEvent *>(event)->globalPos();
            flushSeekToolTip();
            break;
        }
        case QEvent::MouseMove: {
            m_seekTipGlobal = static_cast<QMouseEvent *>(event)->globalPosition().toPoint();
            if (!m_seekTipTimer->isActive())
                m_seekTipTimer->start(); // 合并窗口：期间只更新位置，到期算一次
            break;
        }
        case QEvent::Leave:
            // 拖动中移出不隐藏（保持常显），仅悬停离开时收起；挂起的那次一并作废
            m_seekTipTimer->stop();
            if (!m_seeking)
                QToolTip::hideText();
            break;
        case QEvent::Wheel:
            // 禁止滚轮控制进度条
            return true;
        default:
            break;
        }
    } else if (watched == m_volumeSlider) {
        switch (event->type()) {
        case QEvent::Wheel:
            // N5：接管滑条原生滚轮步进，与播放区同向同步长
            changeVolume(static_cast<QWheelEvent *>(event)->angleDelta().y() > 0
                             ? m_volumeWheelStep
                             : -m_volumeWheelStep);
            return true;
        case QEvent::MouseButtonRelease:
        case QEvent::Leave:
            // 拖动 tooltip 挂在 valueChanged 上（见音量 valueChanged 处注释），此处只管收起
            QToolTip::hideText();
            break;
        default:
            break;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// 进度条悬停 tooltip 的唯一出口：合并节流的落点（eventFilter 只记最后位置）。
// 判据与逐事件路径一字不差——停止态 / 时长未知 / 换算失败一律不显示
void MainWindow::flushSeekToolTip() {
    if (m_playlistPos < 0 || m_duration <= 0.0)
        return;
    // N107：悬停时刻换算全仓一份算法——tooltip 与缩略图共用滑条成员，同值同刻
    // （滑条时长镜像由 updateChapterSlider 随 durationChanged 同批刷）
    const double hoverTime = m_progressSlider->timeAtGlobalX(m_seekTipGlobal.x());
    if (hoverTime < 0.0)
        return;
    QString tip;
    // N77 §2.3：命中查询收（正播身份，key），豁免分派在聚合器内
    const auto cur = playingEntity();
    if (const auto hit = m_marks->hit(hoverTime, playingListUuid(), cur ? cur->key() : QString());
        hit && !hit->title.isEmpty())
        tip = hit->title + QStringLiteral("\n");
    tip += Util::Time::formatTimePercent(hoverTime, m_duration);
    QToolTip::showText(m_seekTipGlobal, tip, m_progressSlider);
}

// N97：视频区拖放。受理判据只有一条——`mimeData()` 有 urls 或有纯文本即受理（N132 起
// 与播放列表同形）：不看后缀、不看有无正播、不枚举目录，"这批放下会发生什么"一律推迟到
// 落下那一刻算一次。三类事件一律消费（Qt 的父链传播以 `isAccepted()` 为准，不受理又不
// 消费，事件会沿控件链上溯到主窗）。`DragLeave` 不属本函数处理面：它携的是
// `QDragLeaveEvent`，不属 `QDropEvent` 家族，取 `position()` / `mimeData()` 即读非法偏移
bool MainWindow::handleVideoDropEvent(QDropEvent *event) {
    const QMimeData *mime = event->mimeData();
    if (!mime->hasUrls() && !mime->hasText())
        return true; // 不受理，也照常消费
    if (event->type() != QEvent::Drop) {
        // 拖动经过（DragEnter / DragMove）：只受理让光标显示可放，不触碰文件系统、
        // 不往返 mpv
        event->acceptProposedAction();
        return true;
    }
    // N132/N133：来源 → 已定形串表（本地与链接一视同仁，纯文本只收已定形串，
    // 转接形态与未定形串一并丢）
    const QStringList entries = Util::Url::entriesFromDrop(*mime);
    if (entries.isEmpty())
        return true;
    const QStringList mediaExts = App::defaultMediaExtensions();
    // 分派门：恰一条且是本地文件才试字幕——混入任何链接即整体走播放集合
    if (entries.size() == 1 && !Util::Url::isNetworkStream(entries.first())) {
        const QFileInfo fi(entries.first());
        if (fi.isFile()) {
            // 字幕判据与"添加字幕"对话框同一张表（每次现读 mpv），且有正播才成立；
            // 不区分在播的是本地文件还是远程流。先判正播，停止态不付那次属性往返。
            // 分类判据用 Util::matchesExtension，两侧大小写不敏感
            if (playingEntity() && Util::matchesExtension(entries.first(), trackExtensions(true))) {
                applySubtitleFile(entries.first(), false);
                event->acceptProposedAction(); // 确实执行了动作才受理
                return true;
            }
            if (Util::matchesExtension(entries.first(), mediaExts)) {
                playFilesFromPaths(entries);
                event->acceptProposedAction();
                return true;
            }
            return true; // 两者都不是 → 静默忽略（落下后无事发生，不预示不报错）
        }
    }
    // 播放集合统一经 Util::Url::enumerateMediaFiles
    const QStringList files = Util::Url::enumerateMediaFiles(entries, mediaExts);
    if (files.isEmpty())
        return true; // 集合空 → 落下后无事发生（列表、正播、前台 tab 都不动）
    playFilesFromPaths(files);
    event->acceptProposedAction();
    return true;
}

// B14：用户音量动作统一收口——钳制、下发 mpv 并直显音量 OSD。
// 三条路径汇入：changeVolume（滚轮/快捷键）、滑条 valueChanged（拖动/点击）。
// 启动恢复刻意绕行：restoreSettings 以 QSignalBlocker 直写滑条并直接 pushVolume，
// 不经此函数——启动路径从此无任何 OSD 调用点
// N108：钳制上界取滑条量程上界（勾选曲线时它大于 m_volumeMax，沿用旧界会把量程
// 顶端钳没），先在显示域钳制、再交 pushVolume 换算下发；OSD 直显钳制后的显示
// 百分比。关态下量程上界即 m_volumeMax、换算恒等
void MainWindow::applyVolume(int value) {
    const int p = qBound(0, value, m_volumeSlider->maximum());
    pushVolume(p);
    m_osd->show(tr("Volume: %1%").arg(p));
}

// N108：显示百分比 → mpv volume 的唯一换算点（用户动作、曲线切换与启动恢复共用）。
// 不含 OSD：用户动作路径由 applyVolume 追加，曲线切换与启动恢复刻意不播
void MainWindow::pushVolume(int displayValue) {
    m_controller->setProperty(QStringLiteral("volume"), m_quadraticVolumeCurve
                                                            ? Util::Volume::mpcToMpv(displayValue)
                                                            : double(displayValue));
}

// N5：统一音量调节入口。以滑条缓存为基准步进后交 applyVolume；
// UI 不在此处回写，由 volumeChanged 观察回流刷新（防环已有 QSignalBlocker）
void MainWindow::changeVolume(int delta) { applyVolume(m_volumeSlider->value() + delta); }

// 播放 / 暂停图标的唯一赋值点（paused 为真出"播放"三角）；现态记入 m_playIconPaused
// 供 retintIcons 重灌
void MainWindow::applyPlayIcon(bool paused) {
    m_playIconPaused = paused;
    m_playButton->setIcon(Ui::themedIcon(paused ? App::iconPlayArrow() : App::iconPause(),
                                         palette().color(QPalette::WindowText)));
}

// 控制行与静音 / 开关 / 齿轮图标按当前调色板重灌——图标内容不随调色板自绘，故初值与
// 外观事件共用这一出口，幂等。开关钮 On 态取 HighlightedText：勾选态底色是样式的
// Highlight，图标取其配套前景。首行守卫兜住控件树建成前到达的样式事件
void MainWindow::retintIcons() {
    if (!m_playButton)
        return;
    const QColor tint = palette().color(QPalette::WindowText);
    const QColor onTint = palette().color(QPalette::HighlightedText);
    applyPlayIcon(m_playIconPaused);
    m_stopButton->setIcon(Ui::themedIcon(App::iconStop(), tint));
    m_prevButton->setIcon(Ui::themedIcon(App::iconSkipPrevious(), tint));
    m_nextButton->setIcon(Ui::themedIcon(App::iconSkipNext(), tint));
    m_trackButton->setIcon(Ui::themedIcon(App::iconTrackChanges(), tint));
    m_settingsButton->setIcon(Ui::themedIcon(App::iconSettings(), tint));
    m_playlistToggle->setIcon(Ui::themedIcon(App::iconFormatListBulleted(), tint, onTint));
    applyMuteState(m_muteAction->isChecked());
    // N168：按表位重染，含当前隐藏的按钮；N173：工具按钮可被脚本置成 checkable，
    // 与列表开关同取 On 态配套前景
    for (int i = 0; i < m_customToolButtons.size(); ++i)
        m_customToolButtons.at(i)->setIcon(
            Ui::themedIcon(m_customToolIconNames.at(i), tint, onTint));
}

// N38：静音状态联动单一出口——菜单勾选与图标按钮同一处刷新，两者共用同一
// QAction 实例故天然同源。勾选态经 QSignalBlocker 直写，不回触发；本函数不播报
// OSD（OSD 由用户动作路径直显，与 B14 音量同构），故启动与恢复期均无 OSD 调用点
void MainWindow::applyMuteState(bool muted) {
    QSignalBlocker blocker(m_muteAction);
    m_muteAction->setChecked(muted);
    m_muteButton->setIcon(Ui::themedIcon(muted ? App::iconVolumeOff() : App::iconVolumeUp(),
                                         palette().color(QPalette::WindowText)));
}

// B11 / N56 §2.7：取名一律读正播实体的显示名 title()（与列表行同一字段，标题与 OSD #2
// 同源）。列表镜像优先——playlist-pos 推送早于新文件装载完成，此刻读属性会拿到上一个
// 文件的残留值（概率性错名的根因），镜像顺序与 mpv 恒一致，按 pos 取实体是确定性来源。
// 不再保留属性兜底（N51 亦不读 mpv 的 filename 属性，basename 语义依赖 mpv 实现）：回刷
// 收编 / duration 推送 / playlist-pos 变化都会再次驱动本函数，空窗期跳过一次刷新即可。
// N37：percent-decode 与 http / WebDAV 末段取名由实体构造期收口（HttpEntity），本处只读
// title() 不再自行加工。N70：分家后 title() 不再等于 fileName()——注入过显示名的表上是
// 频道名 / 服务端标题，未注入者按 fileName() 派生。
QString MainWindow::playingDisplayName() {
    if (const auto e = playingEntity(); e && !e->title().isEmpty())
        return e->title();
    return QString();
}

// N129：空显示名不设标题
void MainWindow::setNowPlayingTitle(int pos, int total, const QString &name) {
    if (name.isEmpty())
        return;
    setWindowTitle(total > 1 && pos < total
                       ? QStringLiteral("[%1/%2] %3").arg(pos + 1).arg(total).arg(name)
                       : name);
}

// 列表直写后 playlist-pos 值不变（同位置替换 / 追加）时 mpv 不推送；
// 只按镜像重算标题，不刷 OSD
void MainWindow::refreshWindowTitle() {
    if (m_closing || m_playlistPos < 0)
        return;
    const int pt = m_playlist->playingTabIndex();
    const int total = pt >= 0 ? int(m_playlist->queueEntitiesOf(pt).size()) : m_playlistPos + 1;
    setNowPlayingTitle(m_playlistPos, total, playingDisplayName());
}

// N7 #2 + N8 Part1：标题与 OSD #2 同源刷新（B11 镜像取名）。
// N25：收编（外部变更落默认 tab）后镜像重新与 mpv 序列一致，但 playlist-pos
// 值不变不会再推送，pos 推送时刻按旧镜像取的错名会挂到下一次切条目——
// 收编后经 playingListAdopted 主动刷新一次
void MainWindow::updateNowPlayingUi() {
    if (m_closing)
        return; // 退出区间：标题归"正在关闭…"所有，正播项随 quit 消失后不再回刷标题与 OSD 文本
    if (m_playlistPos < 0)
        return; // 停止态无"正在播放"可言
    QString name = playingDisplayName();
    const int pt = m_playlist->playingTabIndex();
    const int total = pt >= 0 ? int(m_playlist->queueEntitiesOf(pt).size()) : m_playlistPos + 1;
    if (!name.isEmpty())
        setNowPlayingTitle(m_playlistPos, total, name);
    else
        name = tr("Unknown File");
    m_osd->queue(OsdController::Priority::NowPlaying,
                 QStringLiteral("[%1/%2] %3").arg(m_playlistPos + 1).arg(total).arg(name));
}

// N6：相对 seek。停止态（m_playlistPos<0）无播放位置可寻址，直接忽略；
// 不指定 flags 走 mpv 默认相对关键帧寻址，响应优先于逐帧精度
void MainWindow::seekRelative(int deltaSeconds) {
    if (m_playlistPos < 0)
        return;
    m_controller->command({QStringLiteral("seek"), QString::number(deltaSeconds)});
    // N7 #6：进度跳转 OSD（固定 hh:mm:ss）
    if (m_duration > 0.0) {
        const double target = qBound(0.0, m_timePos + deltaSeconds, m_duration);
        const QString sign =
            deltaSeconds >= 0 ? tr("+%1s").arg(deltaSeconds) : tr("%1s").arg(deltaSeconds);
        m_osd->show(
            tr("Seek: %1 / %2").arg(sign, Util::Time::formatTimePercent(target, m_duration)));
    } else {
        const QString sign =
            deltaSeconds >= 0 ? tr("+%1s").arg(deltaSeconds) : tr("%1s").arg(deltaSeconds);
        m_osd->show(tr("Seek: %1").arg(sign));
    }
}

// N6：速度步进——实时读 speed 属性做读改写（不设观察缓存），
// 钳制到 [0.25, 8]；±0.25 为二进制精确小数，域内累加无舍入误差
void MainWindow::changeSpeed(double delta) {
    const double cur = m_controller->propertyDouble(QStringLiteral("speed"), 1.0);
    const double target = qBound(0.25, cur + delta, 8.0);
    m_controller->setProperty(QStringLiteral("speed"), target);
    // N7 #5：四舍五入至两位小数后去尾零
    double rounded = std::round(target * 100.0) / 100.0;
    QString num = QString::number(rounded, 'f', 2);
    while (num.contains(QLatin1Char('.')) && num.endsWith(QLatin1Char('0')))
        num.chop(1);
    if (num.endsWith(QLatin1Char('.')))
        num.chop(1);
    m_osd->show(tr("Speed: %1x").arg(num));
}

void MainWindow::resetSpeed() {
    m_controller->setProperty(QStringLiteral("speed"), 1.0);
    m_osd->show(tr("Speed: 1x"));
}

// 空白区域点击的焦点兜底：未被交互控件消费的按下事件才冒泡至此。给焦而非清焦——
// 清空 focus_child 后，mac 下次激活会回落到 Tab 链首
void MainWindow::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton)
        resetFocusBaseline();
    QMainWindow::mousePressEvent(event);
}

// N87：未被认领按键的回落出口——Qt 的 shortcut 匹配先于事件投递，焦点链上控件又各取
// 所需，故冒泡到此的键必然插件没要（原本在事件链尽头直接蒸发）。按 mpv 键名注入
// keypress 交给 mpv 默认键位与用户 input.conf；只转按下，延时步进靠 autorepeat 连打。
// N90：让位常态下键已被窗口级过滤器截走、不到此处；它承接的是过滤器缺位的瞬间
// （N156 起句柄稳定、无重建缺位期，留作兜底）——那时否决仍由 event()
// 覆写达成，键按普通投递落到顶级窗
void MainWindow::keyPressEvent(QKeyEvent *event) {
    forwardKeyToMpv(event);
    QMainWindow::keyPressEvent(event);
}

// N90：让位期键盘归属判据（合取式，单点）——让位生效 ∧ 焦点不属于主窗内任何子控件。
// 实测落点是 focusWidget() 归空（Windows 与 X11 一致）：主窗从未设焦点策略（QMainWindow 默认
// NoFocus），clearFocus 与点视频画面 / 点空白都不会把主窗本体设成焦点控件；"等于主窗本体"一条
// 只在将来给主窗开了焦点策略时成立，留作余量。基线期焦点在视频区、让位期由出口清焦，
// 两臂都覆盖。eventFilter 的 windowHandle 分支与
// event() 的 ShortcutOverride 覆写共用；焦点在播放列表侧控件时判据不成立，键盘交回常规派发
bool MainWindow::yieldOwnsKeyboard() const {
    QWidget *fw = QApplication::focusWidget();
    return m_inputYielded && (fw == nullptr || fw == this || fw == m_videoWidget);
}

// N90：让位转发的单点——取名非空即异步注入 keypress，eventFilter 的截断分支与
// keyPressEvent 的兜底出口共用（全仓只允许这一种转发形态）。取名落空即静默返回，
// 吞还是放由调用方决定（截断分支吞、兜底出口放）；只转按下，KeyRelease 不经此
void MainWindow::forwardKeyToMpv(const QKeyEvent *event) {
    // N95：组字期间静默——组字串由 IME 消费，转发会把无关键名夹带进 mpv。Windows
    // 上组字期本无键事件（QWindowsInputContext 不发），此守卫兜底 Esc / Enter 一类
    // 仍以键事件到达者
    if (m_imeComposing)
        return;
    const QString keyName = MpvKey::nameFromEvent(event);
    if (!keyName.isEmpty())
        m_controller->commandAsync({QStringLiteral("keypress"), keyName});
}

// N95：文本转发单点——提交串按 UCS-4 码点拆开逐个注入 keypress（多字符串会被当
// 键名解析失败报 "is not a valid input name"；按码点不按 UTF-16 迭代，代理对拆成
// 孤立 code unit 会各自变成非法字符）。码点 < 32 不发：mpv 的 MP_KEY_IS_UNICODE
// 不认，且这些本就有键名（Tab / ENTER）。仅让位期生效——console 已关时迟到的提交
// 字符不下发，否则字符落成全局键名误触 mpv 绑定
void MainWindow::forwardTextToMpv(const QString &text) {
    if (!m_inputYielded)
        return;
    const auto codePoints = text.toUcs4();
    for (char32_t cp : codePoints) {
        if (cp < 32)
            continue;
        m_controller->commandAsync({QStringLiteral("keypress"), QString::fromUcs4(&cp, 1)});
    }
}

// ---- N157：视频区鼠标透传 ----

// N157：透传门控——每事件现查，不做缓存与切换信号；mini 恒假（指针是小窗唯一
// 操作凭据）
bool MainWindow::mouseForwardingActive() const { return m_forwardMouseEvents && !mini(); }

// N157：视频区局部坐标 → 物理像素。OSD 空间恒等于窗口物理尺寸、默认 vo_gpu 不设
// mouse transform，故恒等映射，逐事件取 DPR；越界坐标原样交 mpv 判 hover
QPoint MainWindow::videoPhysicalPos(const QPointF &videoPos) const {
    const qreal dpr = m_videoWidget->devicePixelRatioF();
    return QPoint(qRound(videoPos.x() * dpr), qRound(videoPos.y() * dpr));
}

// N157：只更新位置（mpv 内部合并连续 move，无须节流）
void MainWindow::forwardMouseMove(const QPointF &videoPos) {
    const QPoint physical = videoPhysicalPos(videoPos);
    m_controller->commandAsync(
        {QStringLiteral("mouse"), QString::number(physical.x()), QString::number(physical.y())});
}

// N157：(-1, -1) 令 mpv 判 hover=false，MOUSE_LEAVE 由它自行合成
void MainWindow::forwardMouseLeave() {
    m_controller->commandAsync(
        {QStringLiteral("mouse"), QStringLiteral("-1"), QStringLiteral("-1")});
}

// N157：按下 / 抬起单点——位置先行，键名带当刻修饰。双击交 mpv 合成（Qt 的
// DblClick 当第二次按下转发）。按下即显式 grab：吞掉按下后 Qt 不建隐式 grab，
// 按住期间区外 move / release 靠它回到视频区；抬起且无按键才释放
void MainWindow::forwardMouseButton(const QMouseEvent *event, bool down) {
    const QString name = MpvKey::nameFromMouseEvent(event);
    if (name.isEmpty())
        return; // 表外按钮：位置与 grab 均跳过
    const QPoint physical = videoPhysicalPos(event->position());
    m_controller->commandAsync(
        {QStringLiteral("mouse"), QString::number(physical.x()), QString::number(physical.y())});
    m_controller->commandAsync({down ? QStringLiteral("keydown") : QStringLiteral("keyup"), name});
    if (down) {
        if (!m_forwardMouseGrabbed) {
            m_videoWidget->grabMouse();
            m_forwardMouseGrabbed = true;
        }
    } else if (m_forwardMouseGrabbed && event->buttons() == Qt::NoButton) {
        m_videoWidget->releaseMouse();
        m_forwardMouseGrabbed = false;
    }
}

// N157：滚轮——先发位置，再按轴发 keypress，scale = |delta|/120（小数刻度由 mpv
// 累积）；零 delta 轴跳过，纯 pixelDelta 事件整条不发。滚轮语义归 mpv，恒消费
bool MainWindow::forwardWheel(const QWheelEvent *event) {
    const QPoint delta = event->angleDelta();
    if (delta.isNull())
        return true; // 纯 pixelDelta 动能滚动：整条不发，仍消费
    const QPoint physical = videoPhysicalPos(event->position());
    m_controller->commandAsync(
        {QStringLiteral("mouse"), QString::number(physical.x()), QString::number(physical.y())});
    if (delta.y() != 0) {
        const QString name = MpvKey::wheelName(false, delta.y() > 0, event->modifiers());
        if (!name.isEmpty())
            m_controller->commandAsync(
                {QStringLiteral("keypress"), name, QString::number(qAbs(delta.y()) / 120.0)});
    }
    if (delta.x() != 0) {
        const QString name = MpvKey::wheelName(true, delta.x() > 0, event->modifiers());
        if (!name.isEmpty())
            m_controller->commandAsync(
                {QStringLiteral("keypress"), name, QString::number(qAbs(delta.x()) / 120.0)});
    }
    return true;
}

// N157：清透传残留——释放 grab，以 RELEASE_ALL（空名 keyup）清 mpv 按住态、(-1,-1)
// 清位置。门控失效时按住态无人释放，OSC 会卡在拖拽态
void MainWindow::clearForwardedMouseState() {
    if (m_forwardMouseGrabbed) {
        m_videoWidget->releaseMouse();
        m_forwardMouseGrabbed = false;
    }
    // 键名显式传空串而非缺参：mpv <0.42.0 的 cmd_key 对缺参键名直接取 [0] 解引用
    // （NULL 即 SIGSEGV）；空串在新旧实现都命中 RELEASE_ALL 分支
    m_controller->commandAsync({QStringLiteral("keyup"), QString()});
    forwardMouseLeave();
}

// N95：让位期输入法承接——组字串维护守卫标志，提交串经文本转发单点逐码点下发。
// console 开启期间主窗置 WA_InputMethodEnabled（onConsoleOpenChanged），事件经
// focusObject（焦点归空即主窗本体）到达此处。标志只在让位期置真：非让位期收到
// 输入法事件（主窗焦点策略将来若有）不得让它卡住键名转发
void MainWindow::inputMethodEvent(QInputMethodEvent *event) {
    m_imeComposing = m_inputYielded && !event->preeditString().isEmpty();
    forwardTextToMpv(event->commitString());
}

// N95：候选窗 / 组字窗位置的单一应答点——写死视频区左上角，跟随 mpv（其 IME 弹出
// 窗总是窗口左上角），不做几何推导、不猜 console 输入行位置。查询矩形语义是 focus
// object 自身局部坐标：落点主窗即主窗局部坐标，m_videoWidget 是主窗直接子件、
// geometry() 即主窗坐标，直接可用（视频区将来挪进容器层须改 mapTo 主窗）。
// 平台侧拿到矩形后还要按 inputItemTransform 映射到窗口坐标，而控件层只在 FocusIn /
// Move / Resize 维护该变换：让位期焦点落回子控件再归空，它仍停在最后一个焦点控件的
// 偏移上，候选窗随之偏到"视频区左上角 + 旧偏移"（实测偶发跑到窗口右上）。故先按逆
// 变换折一次，平台映射回来即恒等于视频区左上角——与变换当下漂在哪一值无关。
// 除这两项外一律回落基类
QVariant MainWindow::inputMethodQuery(Qt::InputMethodQuery query) const {
    switch (query) {
    case Qt::ImCursorRectangle: {
        const QTransform tf = QGuiApplication::inputMethod()->inputItemTransform();
        const QPoint wanted = m_videoWidget->geometry().topLeft();
        const QPointF p = tf.isInvertible() ? tf.inverted().map(wanted) : QPointF(wanted);
        return QRect(p.toPoint(), QSize(1, fontMetrics().height()));
    }
    // 实测：属性已置真时基类这一项仍答成 false，而 §3 的口径是这一项决定平台侧是否
    // 关联输入法——按属性如实答，开关时机才由本方案说了算
    case Qt::ImEnabled:
        return testAttribute(Qt::WA_InputMethodEnabled);
    default:
        return QMainWindow::inputMethodQuery(query);
    }
}

void MainWindow::onPlayRequested(const PlaylistEntity::List &entities, int tab, int index,
                                 double seekTo, PlaylistWidget::PlayMode mode) {
    m_pendingSeekRow = -1; // 丢弃未执行的挂起 seek
    m_pendingSeekTime = -1.0;
    // 同 tab + 同层已由发射侧判过，此处补正播态。轻量支从头播，不开会话——
    // 它不改队列内容，开会话会把有用的回显吞掉（N60）
    if (mode == PlaylistWidget::PlayMode::SwitchInQueue && m_playlistPos >= 0) {
        locateInQueue(index, -1.0, true);
        return;
    }
    if (entities.empty())
        return;
    const bool keepPaused = mode == PlaylistWidget::PlayMode::RebuildPaused;
    // N60 §2.4：整表载入是多命令序列（stop→clear→N×append→pos），以推送会话守卫
    // 覆盖整个函数体——析构关批并发屏障读，终点由 onPushBarrier 按屏障自带终值对账。
    // 守卫作用域含末尾的 pause 与图标更新：本批的迟投回显全在吞域之内
    const PlaylistWidget::PushSession session(m_playlist);
    // R（N56 §2.5）：下发取 playTargets(tab, entities)——喂 mpv 前最后一刻映射的播放
    // 形态，与回显侧的原样回显、reuse 索引键同源同形。N65：交 PlayTarget 整体，
    // 逐文件选项随串下发（合并已收口在 Playlist::playTargets）
    const QVector<PlayTarget> targets = m_playlist->playTargets(tab, entities);
    // mpv 的 playlist-clear 会保留当前播放的条目，先 stop 才能真正清空
    m_controller->command({QStringLiteral("stop")});
    m_controller->command({QStringLiteral("playlist-clear")});
    // 全部按原顺序 append（不自动播），最后以 playlist-pos 启动目标条目：
    // 既避免 idle 下 append-play 瞬态播放 file[0]，也保持 mpv 列表顺序与界面一致
    for (int i = 0; i < targets.size(); ++i) {
        // N104：命令被拒的条目不进 mpv 队列、没有它的 end-file，就地按指针对回
        // 实体标红（targets 与 entities 同序同长；null 实体在口内跳过）
        if (m_controller->loadFile(targets[i].url, QStringLiteral("append"), targets[i].options) !=
            0)
            m_playlist->markPlayRejected(tab, entities.at(i).get());
    }
    if (seekTo > 0.0) {
        // 进度恢复走挂起 seek（与会话恢复同款）：playlist-pos 触发的加载是
        // 异步的，立即 seek 会因文件未就绪而失败；先挂起再启动杜绝竞态，
        // 待目标条目 duration 推送到达且行号匹配时执行一次
        m_pendingSeekRow = index;
        m_pendingSeekTime = seekTo;
    }
    m_controller->setProperty(QStringLiteral("playlist-pos"), index);
    // N30：pause 状态在文件切换后仍然保持——双击播放时显式恢复播放（keepPaused 为假）；
    // 四步式在暂停态下重推则写入 pause=yes 保持暂停。
    // 同值写入不触发属性变化推送，故无多余 pauseChanged / OSD，图标需手动更新（同 locateInQueue）
    m_controller->setProperty(QStringLiteral("pause"), keepPaused);
    applyPlayIcon(keepPaused);
    // 目标行号与缓存相同则 mpv 不推送 playlist-pos，标题与 OSD #2 在此补刷
    if (m_playlistPos == index)
        updateNowPlayingUi();
}

void MainWindow::onRemoveRequested(QList<int> rows) {
    if (rows.isEmpty())
        return; // N60 §2.4：空清单早退先于开批
    // N60 §2.4：逐行 playlist-remove 是一批多命令，会话守卫覆盖整个下发循环
    const PlaylistWidget::PushSession session(m_playlist);
    // 从后往前删，避免索引失效
    std::sort(rows.rbegin(), rows.rend());
    for (int row : rows)
        m_controller->command({QStringLiteral("playlist-remove"), QString::number(row)});
}

void MainWindow::onClearRequested() {
    // N60 §2.4：恒喂 stop→playlist-clear，无空情形；关批后的屏障终值恒为空列表，
    // 由对账走既有"空列表忽略"兜住
    const PlaylistWidget::PushSession session(m_playlist);
    // 同样需要先 stop，否则当前播放的条目会被保留
    m_controller->command({QStringLiteral("stop")});
    m_controller->command({QStringLiteral("playlist-clear")});
}

void MainWindow::onFilesAdded(const PlaylistEntity::List &entities) {
    updateNavigationActions(); // 本地 tab 新增内容影响停止态步进（A16）；播放态由 playlistChanged
                               // 兜底
    // 停止态判据与 togglePause / playlistPrev / playlistNext 同源（m_playlistPos < 0）。
    // 列表增补在停止态是插件内部行为，不推送 mpv：此刻 mpv 队列无人消费——一切播放
    // 经统一入口 onPlayRequested 整表载入（停止态点播放与步进均不兜底旧播放列表）；
    // 推送反而有实害——append-play 在 mpv idle 下会装载并启动追加的首条（N81 变更
    // 记录 1），append 则把条目塞进一份停止态无人读取的残留队列。两皆不取，直接不推
    if (m_playlistPos < 0)
        return;
    // 只有添加到“正在播放”tab 的文件才同步进 mpv 播放列表；
    // 其他 tab 为本地列表，双击播放时整体载入。
    if (!m_playlist->currentIsPlayingTab())
        return;
    // R（N56 §2.5）：下发取喂 mpv 前最后一刻映射的播放形态（与回显同形）；
    // N65：PlayTarget 整体——选项随串进 loadfile
    // N104：标红定位的 tab 与 targets 同源一次取值，循环内不重取（其间无事件循环介入）
    const int tab = m_playlist->playingTabIndex();
    const QVector<PlayTarget> targets = m_playlist->playTargets(tab, entities);
    if (targets.isEmpty()) // N60 §2.4：空清单早退先于开批（不投屏障、不留空会话）
        return;
    const PlaylistWidget::PushSession session(m_playlist); // N60 §2.4：逐条 append-play 后关批
    for (int i = 0; i < targets.size(); ++i) {
        // N104：命令被拒就地标红（append-play 的被拒项同样没有 end-file）
        if (m_controller->loadFile(targets[i].url, QStringLiteral("append-play"),
                                   targets[i].options) != 0)
            m_playlist->markPlayRejected(tab, entities.at(i).get());
    }
}

void MainWindow::applyLoopMode(const QString &mode) {
    if (mode == QLatin1String("file")) {
        m_controller->setProperty(QStringLiteral("loop-file"), QStringLiteral("inf"));
        m_controller->setProperty(QStringLiteral("loop-playlist"), QStringLiteral("no"));
    } else if (mode == QLatin1String("playlist")) {
        m_controller->setProperty(QStringLiteral("loop-file"), QStringLiteral("no"));
        m_controller->setProperty(QStringLiteral("loop-playlist"), QStringLiteral("inf"));
    } else {
        m_controller->setProperty(QStringLiteral("loop-file"), QStringLiteral("no"));
        m_controller->setProperty(QStringLiteral("loop-playlist"), QStringLiteral("no"));
    }
    updateNavigationActions(); // 循环模式切换立即刷新启停（A16）
}

QString MainWindow::currentLoopMode() const {
    if (m_controller->propertyString(QStringLiteral("loop-file")) == QLatin1String("inf"))
        return QStringLiteral("file");
    if (m_controller->propertyString(QStringLiteral("loop-playlist")) == QLatin1String("inf"))
        return QStringLiteral("playlist");
    return QStringLiteral("none");
}

// R3：按需创建/唤起设置对话框（仿 ensureBookmarkEditor 生命周期）。
// 非模态、关闭即销毁；菜单再次触发可重建并恢复已应用值。
void MainWindow::ensureSettingsDialog() {
    if (m_settingsDialog) {
        m_settingsDialog->show();
        m_settingsDialog->raise();
        m_settingsDialog->activateWindow();
        return;
    }
    m_settingsDialog = new SettingsDialog(this, m_controller, App::paths().iniFile());
    m_settingsDialog->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(m_settingsDialog, &QObject::destroyed, this, [this] { m_settingsDialog = nullptr; });
    // N66 §二-9：对话框关闭重评由 PopupCloseWatch 统一兜住（QDialog 在其观察面内），
    // 不再单独连线——重评点单一化
    // N35：ini 键变更转接播放列表——命中远端请求设置（remoteTimeoutSec /
    // ignoreHttpsErrors）时重读 ini 重建 client 并覆盖注册表，下一次求值即生效
    connect(m_settingsDialog, &SettingsDialog::pluginIniKeysChanged, this,
            &MainWindow::onPluginIniKeysChanged);
    m_settingsDialog->show();
}

// 键位收口：逐 Id 应用归一键位（归一单点在 ActionManager::effectiveKeys）。
// 幂等——按 ini 现状重算，调用方不负责"当前处于什么态"；两条路径同码：启动装配 /
// 对话框 Apply 即时生效
void MainWindow::applyShortcutOverrides() {
    if (!m_actions || App::paths().iniFile().isEmpty())
        return;
    const auto keys = m_actions->effectiveKeys(App::paths().iniFile());
    for (ActionManager::Id id : m_actions->orderedIds()) {
        // 不可改绑条目恒用声明默认
        m_actions->applyKey(id,
                            m_actions->modifiable(id) ? keys.value(id) : m_actions->defaultKey(id));
    }
}

// N86：落盘成功后的即时生效——从 ini 重载键位（幂等）。N90：让位分支已删，运行期
// 键位全程与 ini 一致，console 让位不再有"只落盘、关闭后才生效"的运行期中间态。
// N138：AM 键位改完后重建工具动作——被让出 / 新占用的键即刻易主
void MainWindow::applyShortcutsLive() {
    applyShortcutOverrides();
    rebuildToolActions();
}

// console 开 → 让出全部键盘；关 → 收回。让位期键盘归属由焦点位置决定，键位表全程不动：
// 开时做一次性焦点收口并装上窗口级过滤器，关时拆掉过滤器、把焦点基线还给视频区
void MainWindow::onConsoleOpenChanged(bool open) {
    if (open == m_inputYielded)
        return;
    m_inputYielded = open;
    if (open) {
        // 一次性焦点收口：焦点留在播放列表时方向键会被列表认领，console 的历史导航
        // 与移光标失效；期内不维持焦点，落回子控件即归属交回
        resetFocusBaseline();
        attachYieldFilter();
        // N95：让位期启用输入法（mpv console 打开时置 input-ime 的插件侧对形）。
        // 运行期翻转属性平台侧不自动感知，须 update(ImEnabled) 触发重新关联——
        // 不通知要等下一次焦点变动才生效
        setAttribute(Qt::WA_InputMethodEnabled, true);
        QGuiApplication::inputMethod()->update(Qt::ImEnabled);
        // N95 偏离：候选窗 / 组字窗落在哪儿由 inputItemTransform（输入项局部坐标 →
        // 窗口坐标的变换）与本方案答的固定矩形共同决定，控件层只在 FocusIn / Move /
        // Resize 维护该变换。让位期只有 clearFocus、无 FocusIn，它可能停在让位前焦点
        // 控件的偏移上；而此刻 focusObject 即主窗本体，窗口坐标就是主窗局部坐标，
        // 恒等才是正确变换——启用时主动复位，变换有变化即触发 cursorRectangleChanged，
        // 令平台侧按新矩形重摆
        QGuiApplication::inputMethod()->setInputItemTransform(QTransform());
    } else {
        detachYieldFilter();
        // N95：解除输入法。update(ImEnabled) 与开臂对称（缺了要等下一次焦点变动才
        // 解除）；reset() 撤掉未提交的组字，对应 mpv 关闭时恢复 input-ime 原值——
        // 迟到的提交字符另由文本出口的让位门挡住；组字标志一并清零
        setAttribute(Qt::WA_InputMethodEnabled, false);
        QGuiApplication::inputMethod()->update(Qt::ImEnabled);
        QGuiApplication::inputMethod()->reset();
        m_imeComposing = false;
        // 让位期已清空 focus_child，不补这一次，mac 下次激活会回落到链首
        resetFocusBaseline();
    }
}

// 把主窗装成平台窗口自己的事件过滤器，让位期在窗口层截断全部按键（判据见 eventFilter）。
// 装的对象是 windowHandle() 那一个 QWindow；N156 起句柄终身稳定，过滤器装上后全程有效，
// 无重建补装。本函数幂等（同对象重复安装只回调一次），showEvent 里按让位态补装一次作兜底
void MainWindow::attachYieldFilter() {
    if (auto *w = windowHandle())
        w->installEventFilter(this);
}

void MainWindow::detachYieldFilter() {
    if (auto *w = windowHandle())
        w->removeEventFilter(this);
}

// 按需创建/唤起快捷键编辑对话框（仿 ensureSettingsDialog 生命周期）：非模态、
// 复用不重建。对话框是独立顶级窗口，与主窗快捷键天然互不干扰，无需绑定防护
void MainWindow::ensureShortcutsDialog() {
    if (m_shortcutsDialog) {
        m_shortcutsDialog->show();
        m_shortcutsDialog->raise();
        m_shortcutsDialog->activateWindow();
        return;
    }
    m_shortcutsDialog = new ShortcutsDialog(m_actions, App::paths().iniFile(), this);
    m_shortcutsDialog->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(m_shortcutsDialog, &ShortcutsDialog::applied, this, &MainWindow::applyShortcutsLive);
    connect(m_shortcutsDialog, &QObject::destroyed, this, [this] { m_shortcutsDialog = nullptr; });
    m_shortcutsDialog->show();
}

// 按需创建/唤起 mpv 键位编辑对话框（N89，生命周期同 ensureShortcutsDialog）：
// 非模态、复用不重建，重开时对话框自行重读 input.conf 与 input-bindings。
// 注入 MpvController 与 ActionManager 两个只读指针：前者供 input-bindings 读取与
// inputConfPath 取值，后者供 Apply 前的键位冲突提示（只读查键位表）
void MainWindow::ensureMpvBindingDialog() {
    if (m_bindingDialog) {
        m_bindingDialog->show();
        m_bindingDialog->raise();
        m_bindingDialog->activateWindow();
        return;
    }
    m_bindingDialog = new MpvBindingDialog(m_controller, m_actions, m_toolMgr, this);
    m_bindingDialog->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(m_bindingDialog, &QObject::destroyed, this, [this] { m_bindingDialog = nullptr; });
    m_bindingDialog->show();
}

// R3：MpvController::volumeMaxChanged 回调——同步 m_volumeMax 与滑条量程。
// mpv 启动时会立即推送当前值（默认 130），无需手动初始化。
void MainWindow::applyVolumeMax(int v) {
    m_volumeMax = v;
    updateVolumeSliderRange();
}

// N108：滑条量程重算单点（applyVolumeMax 推送与曲线开关切换共用）。勾选曲线时
// 顶端取 mpv 上限的等价百分比（Util::Volume::mpvToMpc），使 P↔V 在整条量程上
// 双向一一对应；关态即 m_volumeMax。setRange 自带钳制：缩量程时越界的当前值
// 被钳回，调用方按需以钳后值重下发
void MainWindow::updateVolumeSliderRange() {
    if (!m_volumeSlider)
        return;
    const int sliderMax =
        m_quadraticVolumeCurve ? qRound(Util::Volume::mpvToMpc(m_volumeMax)) : m_volumeMax;
    m_volumeSlider->setRange(0, sliderMax);
}

void MainWindow::announceScriptReady() { m_scriptVersion->announce(); }

void MainWindow::onMpvShutdown() {
    if (m_thumbs && m_thumbs->shutdownPending())
        return; // 重复 SHUTDOWN：停机握手已在途，不重跑落盘与上报收口
    m_closing = true;
    m_videoWidget->detach();

    // mpv 侧发起退出（终端按 q、其他脚本发 quit）时 closeEvent 不会触发，
    // 在此补保存会话；窗口关闭路径随后到来的重复保存写同值幂等无害
    saveSettings();
    // N74 退出序（规格 §8）：queued 收口（最后一条 Stop）→ 有界 join（200ms）→
    // 超时软停。协议收进驱动器（N99 flushAndJoin）：Unbooted 整体短路在驱动器内判
    // （判据只看闸门、不看指针），线程对象不再出本类。以下必须排在 exit(0) 之前：
    // aboutToQuit 的传输闸门（g_appQuitting）一旦落位，最后那条 Stop 会被 HttpClient
    // 静默吞掉且无任何日志
    m_reportDriver->flushAndJoin(200);
    // shutdown() 返回 true 表示引擎已停机、当场走出口；quit() 在 cplugin 线程实测不兑现
    if (m_thumbs && m_thumbs->shutdown()) {
        QCoreApplication::exit(0);
        return;
    }
}

void MainWindow::saveSettings() {
    // A11：每次进程只落盘一次。关窗路径会保存两次（closeEvent + SHUTDOWN 补存），
    // 第二次发生在窗口隐藏后，isVisible() 等活体状态会被读错
    if (m_settingsSaved)
        return;
    m_settingsSaved = true;

    QSettings settings(App::paths().iniFile(), QSettings::IniFormat);

    // 音量：读 UI 缓存而非实时查询 mpv——SHUTDOWN 后查询可能失败返回空串，
    // toDouble() 得 0 会把音量误存为 0
    settings.setValue(QStringLiteral("volume"), m_volumeSlider->value());

    // N38：静音同音量——读 UI 缓存（勾选态）而非实时查 mpv；无条件写键
    settings.setValue(QStringLiteral("mute"), m_muteAction->isChecked());

    // 播放列表面板可见性：读真相成员而非活体 isVisible()——全屏期面板被重挂且
    // 隐藏、A11 二次保存在窗口隐藏后触发，活体读数都会把该键错写成 false（N66）
    settings.setValue(QStringLiteral("playlistExpanded"), m_playlistVisibleTruth);

    // N119：菜单栏偏好读真相成员——覆盖态 m_menuBar->isVisible() 恒假，读活体会把偏好
    // 错存成 false（A11 在 playlistExpanded 上踩过的同一坑）
    settings.setValue(QStringLiteral("menuBarVisible"), m_menuBarVisibleTruth);

    // N10：窗口几何/最大化不再落盘（启动恒为固定默认尺寸 960×600）

    // 会话恢复入口（Q1 方案 A）：记录最后播放的非默认列表。N57 §2.7 把键从名字换成身份
    // （`lastListUuid`）；N59 §3.1 把落点从"此刻同步目标 + 停留列表兜底"三级判定收成一级
    // ——只认**最后一次主动设定的播放目标**，停留位置完全不参与。于是形状 A（从未在非默认
    // 列表播过、关闭时焦点停在别处）与收编（播放目标真的搬回默认列表）两处错记消失，而 N53
    // 修订 3 要救的"刷新失败 / 祖先层整枝归位后仍回到那张表"由这份历史记录承载（§3.5）
    // 仅当本次进程发生过播放才更新/清除（A13）：未播放就关闭属于会话延续，
    // 上次保存的键与各列表记忆仍然有效，不得清空。
    if (m_playedThisSession) {
        const QUuid target = m_playlist->lastPlayingTargetUuid();
        if (target != kDefaultListUuid)
            settings.setValue(QStringLiteral("lastListUuid"),
                              target.toString(QUuid::StringFormat::WithoutBraces));
        else
            settings.remove(QStringLiteral("lastListUuid"));
    }

    // per-tab 记忆随各播放列表一并落盘
    m_playlist->savePlaylists();
}

void MainWindow::restoreSettings() {
    QSettings settings(App::paths().iniFile(), QSettings::IniFormat);

    // R3：循环模式 / 硬件解码 / 音量上限 改由 mpv 自管（mpv.conf + observe），
    // 插件 INI 不再读写这三项；启动期经 MpvController::volumeMaxChanged 推送
    // 经 applyVolumeMax 同步滑条量程（见 connectController）。

    // 音量步长（插件本体选项，缺键回落常量默认）
    m_volumeWheelStep =
        settings.value(QStringLiteral("volumeWheelStep"), App::volumeWheelStepDefault()).toInt();
    m_volumeKeyStep =
        settings.value(QStringLiteral("volumeKeyStep"), App::volumeKeyStepDefault()).toInt();

    // N108：曲线开关先于音量块——恢复钳制与量程都须按曲线取等价百分比；缺键 false。
    // 此刻 m_volumeMax 尚为构造默认 130（volume-max 推送晚于恢复），推送到达后
    // 经 updateVolumeSliderRange 按同一曲线重算，自然对齐
    m_quadraticVolumeCurve =
        settings.value(QStringLiteral("quadraticVolumeCurve"), App::quadraticVolumeCurveDefault())
            .toBool();
    updateVolumeSliderRange();
    // N107：悬停缩略图开关（缺键开）；读法与音量族同形（先于任何装配动作——
    // 会话机已在构造期装配，此处置位即生效）
    m_hoverThumbnailEnabled =
        settings.value(QStringLiteral("hoverThumbnail"), App::hoverThumbnailDefault()).toBool();
    m_thumbs->setEnabled(m_hoverThumbnailEnabled);
    // N155：Tools 菜单的 mpv menu-data 段开关（INI 键 showMpvMenuData，缺键关；
    // 运行期变更经 onPluginIniKeysChanged 更新成员）
    m_showMpvMenuData =
        settings.value(QStringLiteral("showMpvMenuData"), App::showMpvMenuDataDefault()).toBool();
    // N157：鼠标透传开关（INI 键 forwardMouseEvents，缺键关）。开启即置
    // window-dragging=no——嵌入形态下 mpv 拖窗会与插件窗口管理打架；只置不还，
    // 透传关后该值惰性，还原反而引入"用户原值"的歧义
    m_forwardMouseEvents =
        settings.value(QStringLiteral("forwardMouseEvents"), App::forwardMouseEventsDefault())
            .toBool();
    if (m_forwardMouseEvents)
        m_controller->setProperty(QStringLiteral("window-dragging"), false);
    if (settings.contains(QStringLiteral("volume"))) {
        // N108：INI 的 volume 键含义恒为"滑条显示值"——钳到当前量程（滑条上界，即
        // 等价百分比量程）后按曲线换算下发，滑条写同值（仍带 QSignalBlocker）
        const int p = qRound(qBound(0.0, settings.value(QStringLiteral("volume")).toDouble(),
                                    double(m_volumeSlider->maximum())));
        pushVolume(p);
        QSignalBlocker blocker(m_volumeSlider);
        m_volumeSlider->setValue(p);
    }

    // N38：静音恢复——以 mpv 侧 mute 属性当前值为准：属性为真则跟随不下发，
    // 为假则以 ini 为准下发（无键即默认未静音）；判定不问属性来源（mpv.conf /
    // 命令行 / 其它脚本同效）。此处必须实时读属性：恢复早于事件线程启动，尚无推送
    if (!m_controller->propertyFlag(QStringLiteral("mute"), false))
        m_controller->setProperty(QStringLiteral("mute"),
                                  settings.value(QStringLiteral("mute"), false).toBool());

    // N10：窗口几何/最大化不再恢复，INI 遗留键
    // （windowMaximized/windowWidth/windowHeight）读侧删除后自然忽略

    // 播放列表面板可见性
    if (settings.value(QStringLiteral("playlistExpanded"), false).toBool())
        setPlaylistVisible(true);

    // N119：菜单栏偏好（缺键 true）——挡回调回放勾选态，再收口一次可见性。时点在首次
    // show 之前，布局重排经占位符事件链触发合并落位，与退出全屏同款。
    m_menuBarVisibleTruth = settings.value(QStringLiteral("menuBarVisible"), true).toBool();
    {
        QAction *menuBarAction = m_actions->action(ActionManager::Id::MenuBar);
        QSignalBlocker blocker(menuBarAction);
        menuBarAction->setChecked(m_menuBarVisibleTruth);
    }
    initMenuBarOwnership();
    applyFrame();

    // N57 §2.7：会话键改用身份——上次播放的非默认列表按身份直查注册表，命中才换算
    // 视图坐标并切换（currentChanged 联动自动选中该表记忆的最后播放项）；查不到或
    // 停在默认列表则不动。旧键 lastTabName 不读也不删（与 windowMaximized 等遗留键
    // 同一口径：读侧删除即自然忽略）
    // N59 §3.4：键指向已删列表（删除当前列表时不设清理点）就在这道直查上自然落空——
    // 不切 tab 即落默认列表，无须警告也不须清 INI
    if (const Playlist *last = m_listRegistry->find(
            QUuid::fromString(settings.value(QStringLiteral("lastListUuid")).toString()))) {
        const int idx = m_playlist->tabIndexOfList(last->uuid());
        if (idx > 0)
            m_playlist->requestTab(idx); // 空闲时逐字等价于 setCurrentIndex，忙时自动排队
    }

    // N113：OSD 形态（缺键回落常量默认；非法值经 modeFromIniValue 落缺省形态）
    const auto osdMode = OsdController::modeFromIniValue(
        settings.value(QStringLiteral("osdMode"), App::osdModeDefault()).toString());
    m_osd->setMode(osdMode);
    m_cacheOsd->setEnabled(osdMode != OsdController::Mode::Off);

    updateNavigationActions(); // A16：启动恢复完成后的初始启停状态
}

void MainWindow::updateTimeDisplay() {
    m_timeLabel->setText(formatTimePair(m_timePos, m_duration));
    if (!m_seeking && m_duration > 0.0)
        m_progressSlider->setValue(int(m_timePos / m_duration * 1000.0));
}

// N166：控制栏形态小时不补零、封顶只看总时长折得的小时数达 1000（已播照实），
// 与 Util::Time 格式化出口的小时补零形态不同，只复用其拆解、自行拼串
namespace {
QString joinClock(const Util::Time::Parts &p) {
    if (p.hours > 0)
        return QStringLiteral("%1:%2:%3")
            .arg(p.hours)
            .arg(p.minutes, 2, 10, QLatin1Char('0'))
            .arg(p.seconds, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2")
        .arg(p.minutes, 2, 10, QLatin1Char('0'))
        .arg(p.seconds, 2, 10, QLatin1Char('0'));
}
} // namespace

QString MainWindow::formatTimePair(double position, double duration) {
    const QString elapsed = joinClock(Util::Time::split(position));
    const Util::Time::Parts totalParts = Util::Time::split(duration);
    const QString total = totalParts.hours >= 1000 ? QStringLiteral("-") : joinClock(totalParts);
    return QStringLiteral("%1 / %2").arg(elapsed, total);
}

// ---- N13：轨道文案与切换 ----

qint64 MainWindow::trackBitrate(const MpvController::TrackInfo &t) const {
    if (t.demuxBitrate > 0)
        return t.demuxBitrate;
    if (t.metadataBPS > 0)
        return t.metadataBPS;
    return 0;
}

QString MainWindow::formatTrackText(const MpvController::TrackInfo &t) const {
    // 本地外挂流固定格式：[local] 文件名 [语言] (格式)
    if (t.external) {
        QString fn = QFileInfo(t.externalFilename).fileName();
        if (fn.isEmpty())
            fn = t.externalFilename;
        QString lang = t.lang.isEmpty() ? QStringLiteral("und") : t.lang;
        QString inner = t.codec;
        QString result = QStringLiteral("[local] %1 [%2]").arg(fn, lang);
        if (!inner.isEmpty())
            result += QStringLiteral(" (%1)").arg(inner);
        else
            result += QStringLiteral(" (%1)").arg(QStringLiteral("unknown"));
        if (t.isDefault)
            result += QStringLiteral(" [default]");
        return result;
    }

    QString namePart = t.title;
    QString lang = t.lang.isEmpty() ? QStringLiteral("und") : t.lang;
    QStringList inner;
    if (!t.codec.isEmpty())
        inner << t.codec;
    if (t.type == QLatin1String("video")) {
        if (t.demuxW > 0 && t.demuxH > 0)
            inner << QStringLiteral("%1x%2").arg(t.demuxW).arg(t.demuxH);
        if (t.demuxFps > 0.0) {
            QString s = QString::number(t.demuxFps, 'f', 2);
            if (s.contains(QLatin1Char('.'))) {
                while (s.endsWith(QLatin1Char('0')))
                    s.chop(1);
                if (s.endsWith(QLatin1Char('.')))
                    s.chop(1);
            }
            s += QStringLiteral("fps");
            inner << s;
        }
        qint64 br = trackBitrate(t);
        if (br > 0)
            inner << QString::number((br + 500) / 1000) + QStringLiteral("kbps");
    } else if (t.type == QLatin1String("audio")) {
        if (t.demuxSamplerate > 0) {
            QString s = QString::number(t.demuxSamplerate / 1000.0, 'f', 1);
            if (s.contains(QLatin1Char('.'))) {
                while (s.endsWith(QLatin1Char('0')))
                    s.chop(1);
                if (s.endsWith(QLatin1Char('.')))
                    s.chop(1);
            }
            s += QStringLiteral("kHz");
            inner << s;
        }
        if (t.demuxChannelCount > 0)
            inner << QStringLiteral("%1ch").arg(t.demuxChannelCount);
        qint64 br = trackBitrate(t);
        if (br > 0)
            inner << QString::number((br + 500) / 1000) + QStringLiteral("kbps");
    }
    // sub 仅 codec，已加入

    QString result;
    if (!namePart.isEmpty())
        result = namePart + QStringLiteral(" ");
    result += QStringLiteral("[%1]").arg(lang);
    if (!inner.isEmpty())
        result += QStringLiteral(" (%1)").arg(inner.join(QStringLiteral(", ")));
    if (t.isDefault)
        result += QStringLiteral(" [default]");
    return result;
}

// 当前文件某类轨道的快照，按 id 升序——三组轨道子菜单与轨道切换按钮的分组都从这份取表出生，
// 故条目顺序全仓一致
QList<MpvController::TrackInfo> MainWindow::tracksOfType(const QString &type) const {
    QList<MpvController::TrackInfo> result;
    for (const auto &t : m_tracks)
        if (t.type == type)
            result.append(t);
    std::sort(result.begin(), result.end(),
              [](const MpvController::TrackInfo &a, const MpvController::TrackInfo &b) {
                  return a.id < b.id;
              });
    return result;
}

// N119：轨道动态段——四个子菜单当场新建、现读现填。追加"添加"项的形态留在调用点
// （分组函数只管选择条目）。启用判据在构建时判定：视频组看视频轨，其余三组看正播
// 实体——0 轨恰是"添加"的用武之地，不按轨道数判禁用
void MainWindow::buildTrackSection(QMenu &parent) {
    QMenu *video = parent.addMenu(tr("Video"));
    addTrackSelectionGroup(video, QStringLiteral("video"));
    video->setEnabled(!tracksOfType(QStringLiteral("video")).isEmpty());

    // 正播实体取一次、两处共用（音频等三组的启用与 AI 生成入口的能力位同拍）
    const PlaylistEntity::Ptr playing = playingEntity();
    const bool hasPlaying = playing != nullptr;
    QMenu *audio = parent.addMenu(tr("Audio"));
    addTrackSelectionGroup(audio, QStringLiteral("audio"));
    appendTrackAddAction(audio, false);
    audio->setEnabled(hasPlaying);

    QMenu *sub = parent.addMenu(tr("Subtitle"));
    addSubtitleSelectionGroup(sub, false);
    appendTrackAddAction(sub, true);
    // N146：AI 字幕生成入口挂字幕子菜单末尾——buildTrackSection 是 Kind::Tracks 段的
    // 唯一装配出口，播放菜单与视频区右键菜单两个渲染面同源出现（同一动作主实例，
    // 禁用一次处处生效）。启用判据三件：有在播实体、能力位为真、当前没有在跑任务
    // （本函数每次 aboutToShow 整段重建，取的是当刻镜像；真正的门在点开始的复核）
    QAction *generate = m_actions->action(ActionManager::Id::GenerateSubtitle);
    if (!sub->isEmpty())
        sub->addSeparator();
    sub->addAction(generate);
    generate->setEnabled(playing && playing->supportsSecondaryDecode() &&
                         !(m_aiSubtitleJob && m_aiSubtitleJob->isRunning()));
    sub->setEnabled(hasPlaying);

    QMenu *secondary = parent.addMenu(tr("Secondary Subtitle"));
    addSubtitleSelectionGroup(secondary, true);
    appendTrackAddAction(secondary, true, true);
    secondary->setEnabled(hasPlaying);
}

// N96：轨道子菜单"添加"项装配单点——条件分隔线（菜单非空才加，0 轨时添加项顶格、不留
// 悬空分隔线）+ 动作。动作不可勾选、不进 tracksOfType 的任何分组函数，与"选择条目"
// 分属两件事。整菜单每次 aboutToShow 重建，动作连同其连接一起随 clear() 销毁，
// 无累积连接之虞
void MainWindow::appendTrackAddAction(QMenu *menu, bool subtitle, bool secondary) {
    if (!menu->isEmpty())
        menu->addSeparator();
    QAction *add = menu->addAction(subtitle ? tr("Add Subtitle…") : tr("Add Audio…"));
    if (subtitle)
        connect(add, &QAction::triggered, this, [this, secondary] { addSubtitleTrack(secondary); });
    else
        connect(add, &QAction::triggered, this, &MainWindow::addAudioTrack);
}

// 单路组（视频 / 音频）：这类轨道没有"第二路"概念，selected 即当前轨，出口一律
// switchToTrack
void MainWindow::addTrackSelectionGroup(QMenu *menu, const QString &type) {
    for (const auto &t : tracksOfType(type)) {
        QAction *a = menu->addAction(formatTrackText(t));
        a->setCheckable(true);
        a->setChecked(t.selected);
        MpvController::TrackInfo copy = t;
        connect(a, &QAction::triggered, this, [this, copy] { switchToTrack(copy); });
    }
}

// N94：字幕选择条目的唯一体——播放菜单的两组与轨道切换按钮的两个分组都从这里出生，故判据
// 全仓只此一份。两组都列全量字幕轨，不排除已被对方占用的那条——"同一条只能落在一组"
// 由点击时的抢占下发体现（见 switchToTrack / switchToSecondarySubtitle）
void MainWindow::addSubtitleSelectionGroup(QMenu *menu, bool secondary) {
    const int mainSelection = secondary ? 1 : 0;
    const QList<MpvController::TrackInfo> subs = tracksOfType(QStringLiteral("sub"));

    // N96：0 轨时 None 无所指（没有轨可关），不添加——字幕组与音频组一样可只剩"添加"项
    if (!subs.isEmpty()) {
        bool noneSelected = true;
        for (const auto &t : subs)
            if (t.mainSelection == mainSelection)
                noneSelected = false;

        QAction *none = menu->addAction(tr("None"));
        none->setCheckable(true);
        none->setChecked(noneSelected);
        if (secondary)
            connect(none, &QAction::triggered, this, &MainWindow::disableSecondarySubtitles);
        else
            connect(none, &QAction::triggered, this, &MainWindow::disableSubtitles);
    }

    for (const auto &t : subs) {
        QAction *a = menu->addAction(formatTrackText(t));
        a->setCheckable(true);
        a->setChecked(t.mainSelection == mainSelection);
        MpvController::TrackInfo copy = t;
        if (secondary)
            connect(a, &QAction::triggered, this,
                    [this, copy] { switchToSecondarySubtitle(copy); });
        else
            connect(a, &QAction::triggered, this, [this, copy] { switchToTrack(copy); });
    }
}

// B18：轨道切换按钮的显隐与启用由 m_tracks 派生。刷新点随输入走：tracksChanged（轨道
// 表）/ playlistPosChanged（正播实体）/ END_FILE 会话态重置（清空 m_tracks 即隐藏）
void MainWindow::updateTrackButton() {
    int v = 0, a = 0, s = 0;
    for (const auto &t : m_tracks) {
        if (t.type == QLatin1String("video"))
            ++v;
        else if (t.type == QLatin1String("audio"))
            ++a;
        else if (t.type == QLatin1String("sub"))
            ++s;
    }
    const bool visible = (v > 1) || (a > 1) || (s > 0);
    if (m_trackButton) {
        m_trackButton->setVisible(visible);
        m_trackButton->setEnabled(visible);
    }
}

void MainWindow::showTrackMenu() {
    QMenu menu(this);
    const QList<MpvController::TrackInfo> videos = tracksOfType(QStringLiteral("video"));
    const QList<MpvController::TrackInfo> audios = tracksOfType(QStringLiteral("audio"));
    const QList<MpvController::TrackInfo> subs = tracksOfType(QStringLiteral("sub"));

    bool hasPrev = false;
    if (videos.size() > 1) {
        QAction *header = menu.addAction(tr("Video"));
        header->setEnabled(false);
        addTrackSelectionGroup(&menu, QStringLiteral("video"));
        hasPrev = true;
    }
    if (audios.size() > 1) {
        if (hasPrev)
            menu.addSeparator();
        QAction *header = menu.addAction(tr("Audio"));
        header->setEnabled(false);
        addTrackSelectionGroup(&menu, QStringLiteral("audio"));
        hasPrev = true;
    }
    if (!subs.isEmpty()) {
        if (hasPrev)
            menu.addSeparator();
        QAction *header = menu.addAction(tr("Subtitle"));
        header->setEnabled(false);
        addSubtitleSelectionGroup(&menu, false);

        menu.addSeparator();
        QAction *secHeader = menu.addAction(tr("Secondary Subtitle"));
        secHeader->setEnabled(false);
        addSubtitleSelectionGroup(&menu, true);
    }
    if (menu.isEmpty())
        return;
    const QPoint pos = m_trackButton
                           ? m_trackButton->mapToGlobal(QPoint(0, m_trackButton->height()))
                           : QCursor::pos();
    menu.exec(pos);
}

void MainWindow::switchToTrack(const MpvController::TrackInfo &t) {
    QString prop;
    QString prefix;
    if (t.type == QLatin1String("video")) {
        prop = QStringLiteral("vid");
        prefix = tr("Video: ");
    } else if (t.type == QLatin1String("audio")) {
        prop = QStringLiteral("aid");
        prefix = tr("Audio: ");
    } else if (t.type == QLatin1String("sub")) {
        prop = QStringLiteral("sid");
        prefix = tr("Subtitle: ");
    } else {
        return;
    }
    // N94：抢占——mpv 不允许主 / 第二字幕同为一条，目标是第二字幕时先把它关掉。
    // 两条都同步下发，调用次序即 mpv 侧执行次序
    if (t.type == QLatin1String("sub") && t.mainSelection == 1)
        m_controller->setProperty(QStringLiteral("secondary-sid"), QStringLiteral("no"));
    m_controller->setProperty(prop, int(t.id));
    m_osd->show(prefix + formatTrackText(t));
}

void MainWindow::disableSubtitles() {
    m_controller->setProperty(QStringLiteral("sid"), QStringLiteral("no"));
    m_osd->show(tr("Subtitle: None"));
}

// N94：第二字幕。与 switchToTrack 的 sub 分支对称——抢占方向反过来（目标是主字幕
// 时先关 sid），关闭只动 secondary-sid、不碰 sid
void MainWindow::switchToSecondarySubtitle(const MpvController::TrackInfo &t) {
    if (t.mainSelection == 0)
        m_controller->setProperty(QStringLiteral("sid"), QStringLiteral("no"));
    m_controller->setProperty(QStringLiteral("secondary-sid"), int(t.id));
    m_osd->show(tr("Secondary Subtitle: ") + formatTrackText(t));
}

void MainWindow::disableSecondarySubtitles() {
    m_controller->setProperty(QStringLiteral("secondary-sid"), QStringLiteral("no"));
    m_osd->show(tr("Secondary Subtitle: None"));
}

// ——N96 手动添加音频轨 / 字幕轨——

// N97：清单取值单点——对话框过滤器与视频区拖放的字幕判据共用，读取形态一字不动
QStringList MainWindow::trackExtensions(bool subtitle) const {
    // 扩展名现读 mpv 的 --sub-auto-exts / --audio-exts（运行期可读，值形如逗号紧拼，
    // 维护者实测确认），跟随用户 mpv.conf 的自定义走，比写死更准；读失败或读到空才回退
    // Constants.h 的内置清单（读空回退的分歧已裁决接受）。值按 mpv 的形态原样采信——
    // mpv 自己也不裁空格，插件替它裁只会比 mpv 更宽容。主字幕与第二字幕同一张表
    QStringList exts = m_controller
                           ->propertyString(subtitle ? QStringLiteral("sub-auto-exts")
                                                     : QStringLiteral("audio-exts"))
                           .split(u',', Qt::SkipEmptyParts);
    if (exts.isEmpty())
        exts = subtitle ? App::defaultSubtitleExtensions() : App::defaultAudioExtensions();
    return exts;
}

// "添加"项对话框过滤器（N96）
QString MainWindow::trackFileFilter(bool subtitle) const {
    const QString patterns = Util::extensionPatterns(trackExtensions(subtitle)).join(u' ');
    return subtitle ? tr("Subtitle files (%1);;All files (*)").arg(patterns)
                    : tr("Audio files (%1);;All files (*)").arg(patterns);
}

// 选文件 → 下发 → 成败 OSD（同步 command 的返回码即成败）。取消对话框静默、无任何下发；
// 成功播文件名（B12：不带路径防 OSD 长文本越界），失败播 mpv 错误文本。
// Qt 来源的路径拿到即转原生分隔符（B15）
void MainWindow::addAudioTrack() {
    const QString path =
        QFileDialog::getOpenFileName(this, tr("Add Audio"), QString(), trackFileFilter(false));
    if (path.isEmpty())
        return;
    // audio-add 默认 <select>，加完即成当前音频轨——"添加并设为选中"由 mpv 的默认行为
    // 兑现，插件不额外下发；不传 title：mpv 自行解析文件、用媒体元数据作轨道名，
    // 插件拿不到更准的
    const int err = m_controller->command({QStringLiteral("audio-add"), Util::Url::toNative(path)});
    if (err != 0) {
        m_osd->show(tr("Failed to add audio: %1").arg(MpvController::errorString(err)));
        return;
    }
    m_osd->show(tr("Audio: ") + QFileInfo(path).fileName());
}

void MainWindow::addSubtitleTrack(bool secondary) {
    const QString path =
        QFileDialog::getOpenFileName(this, tr("Add Subtitle"), QString(), trackFileFilter(true));
    if (path.isEmpty())
        return; // 对话框取消
    applySubtitleFile(path, secondary);
}

// N97：对话框入口与视频区拖放共用的下发收口（拖放传 secondary = false，即替换主字幕）。
// 成功播文件名（B12：不带路径防 OSD 长文本越界），失败播 mpv 错误文本
void MainWindow::applySubtitleFile(const QString &path, bool secondary) {
    // 主字幕走默认 <select>，加完即成当前字幕；第二字幕传 auto 止于"加进来"——sub-add
    // 没有"加为第二字幕"的形态，而用默认 select 会先抢主字幕，随后转第二字幕时撞上 N94
    // 的"同一条不可兼具"。选中由用户随后点条目走 switchToSecondarySubtitle 的既有出口
    QStringList cmd{QStringLiteral("sub-add"), Util::Url::toNative(path)};
    if (secondary)
        cmd << QStringLiteral("auto");
    const int err = m_controller->command(cmd);
    if (err != 0) {
        m_osd->show(tr("Failed to add subtitle: %1").arg(MpvController::errorString(err)));
        return;
    }
    // 第二字幕此刻还只是条尚未归属槽位的字幕轨，播"字幕"而非"第二字幕"（要等用户点选、
    // 真占上 secondary-sid 时由那条路径播轨道名）
    m_osd->show(tr("Subtitle: ") + QFileInfo(path).fileName());
}

// ——N134：Tools 菜单——

// 分隔线防重单点：菜单为空或上一条已是分隔线时不追加（N135 的 menu-data 段同用）
static void appendMenuSeparator(QMenu &menu) {
    const QList<QAction *> actions = menu.actions();
    if (!actions.isEmpty() && !actions.constLast()->isSeparator())
        menu.addSeparator();
}

// 键为 joinPath 拼出的规范化前缀路径；调用方按列表序推进，父菜单尾恰为首个命中
// 条目的落位，同前缀后续条目经缓存并入
static QMenu *ensureToolSubmenu(QMenu &menu, QHash<QString, QMenu *> &submenus,
                                const QString &prefixKey, const QString &title) {
    if (auto it = submenus.constFind(prefixKey); it != submenus.constEnd())
        return it.value();
    QMenu *sub = menu.addMenu(title);
    submenus.insert(prefixKey, sub);
    return sub;
}

// N134：名称经 pathSegments 分段，最后一段是叶子文本，前面的段依次找 / 建子菜单。
// 条目与连接都是渲染期对象，随 clear() 消亡——叶子除外：N138 起用常驻工具动作组，
// clear() 只摘除不销毁。N135 的 mpv menu-data 段按 N155 的 ini 开关决定是否前置；
// 开启时顺序为 mpv 段、分隔线、插件工具、分隔线——两段皆空时只剩描述表追加的
// 编辑入口（前导分隔线由助手判据自然压住）
void MainWindow::buildToolSection(QMenu &menu) {
    // N155：开关由启动恢复与设置 Apply 维护，菜单展开只读成员
    if (m_showMpvMenuData) {
        buildMpvMenuItems(menu, m_controller->menuData());
        appendMenuSeparator(menu);
    }
    QHash<QString, QMenu *> submenus;
    const QList<CustomTool> &tools = m_toolMgr->tools();
    Q_ASSERT(m_toolActions.size() == tools.size()); // 等长由 rebuildToolActions 保证
    for (int i = 0; i < tools.size(); ++i) {
        const QStringList segments = CustomToolManager::pathSegments(tools.at(i).name);
        if (segments.isEmpty())
            continue;
        if (!toolIsRenderable(tools.at(i)))
            continue; // N173：隐藏条目不参与子菜单链创建
        QMenu *parent = &menu;
        for (int j = 0; j + 1 < segments.size(); ++j) {
            const QString prefixKey = CustomToolManager::joinPath(segments.mid(0, j + 1));
            parent = ensureToolSubmenu(*parent, submenus, prefixKey, segments.at(j));
        }
        parent->addAction(m_toolActions.at(i));
    }
    appendMenuSeparator(menu);
}

// N138：工具键要有快捷键，动作就必须常驻——随菜单 clear() 消亡的渲染期对象留不住
// QKeySequence。装不装键由 planKeys 单点判定（AM 占用与工具间重键都不装，菜单项照常
// 存在）；动作双挂载主窗，快捷键才不随菜单栏隐藏失活
void MainWindow::rebuildToolActions() {
    const CustomToolManager::KeyPlan plan =
        CustomToolManager::planKeys(m_toolMgr->tools(), m_actions->claimedKeys());
    qDeleteAll(m_toolActions);
    m_toolActions.clear();
    const QList<CustomTool> &tools = m_toolMgr->tools();
    m_toolActions.reserve(tools.size());
    for (int i = 0; i < tools.size(); ++i) {
        const QStringList segments = CustomToolManager::pathSegments(tools.at(i).name);
        auto *act = new QAction(segments.value(segments.size() - 1), this);
        const QKeySequence &key = plan.installed.at(i);
        if (!key.isEmpty())
            act->setShortcut(key);
        addAction(act);
        connect(act, &QAction::triggered, this, [this, tool = tools.at(i)] { runTool(tool); });
        applyScriptActionState(*act, tools.at(i));
        m_toolActions.append(act);
    }
    for (const CustomToolManager::KeyConflict &c : plan.conflicts)
        OXBOW_LOG_WARNING() << "tool shortcut" << c.key.toString(QKeySequence::PortableText)
                            << "not installed; already claimed by" << c.owner;
}

ControlBarToolBox::ControlBarToolBox(QWidget *parent) : QWidget(parent) {
    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(8);
}

// N168：先删后建，只换容器内容不动锚点；barShow 行才出生，表序即按钮序。建完隐藏，
// 显隐交 reflow；点击复用 runToolCommand，tooltip 取名字末段
void MainWindow::rebuildControlBarButtons() {
    qDeleteAll(m_customToolButtons);
    m_customToolButtons.clear();
    m_customToolIconNames.clear();
    if (!m_leftToolBar || !m_rightToolBar)
        return;
    const QList<CustomTool> &tools = m_toolMgr->tools();
    m_customToolButtons.reserve(tools.size());
    m_customToolIconNames.reserve(tools.size());
    for (const CustomTool &tool : tools) {
        if (!tool.barShow)
            continue;
        if (!toolIsRenderable(tool))
            continue; // N173：绑定落空 / 隐藏不建按钮，m_customToolButtons 不留空位
        auto *button = new QPushButton(QString());
        // icon / tooltip 非空即覆盖，空值回退 barIcon 与名字末段；checked 落按钮
        // 激活态，disabled 置灰
        const std::optional<ScriptActionSpec::ScriptAction> action = boundAction(tool);
        QString iconName = tool.barIcon;
        QString tooltip = CustomToolManager::pathSegments(tool.name).constLast();
        if (action) {
            if (!action->icon.isEmpty())
                iconName = action->icon;
            if (!action->tooltip.isEmpty())
                tooltip = action->tooltip;
            button->setCheckable(action->checkable);
            if (action->checkable)
                button->setChecked(action->checked);
            button->setEnabled(!action->disabled);
        }
        button->setToolTip(tooltip);
        button->setFixedSize(36, 36);
        button->setIconSize(QSize(24, 24));
        button->setFocusPolicy(Qt::NoFocus);
        // 双色染色与列表开关同理：绑定动作可把按钮置成 checkable，On 态配套前景
        // 才压得住勾选底色；非 checkable 按钮取不到 QIcon::On，多传一参无副作用
        button->setIcon(Ui::themedIcon(iconName, palette().color(QPalette::WindowText),
                                       palette().color(QPalette::HighlightedText)));
        connect(button, &QAbstractButton::pressed, this, &MainWindow::resetFocusBaseline);
        connect(button, &QPushButton::clicked, this, [this, tool] { runTool(tool); });
        (tool.barSide == BarSide::Right ? m_rightToolBar : m_leftToolBar)->addButton(button);
        button->hide();
        m_customToolButtons.append(button);
        m_customToolIconNames.append(iconName);
    }
    reflowControlBarButtons();
}

// N168：显隐唯一判定点。W 与 syncVideoGeometry 同源；恒预留轨道钮一槽（-1），故其
// 显隐不增减按钮数。显隐只认全局表序、不按 barSide 分层
void MainWindow::reflowControlBarButtons() {
    if (!m_videoPlaceholder)
        return;
    const int w = fullscreen() ? width() : m_videoPlaceholder->width();
    const int budget = m_controlSlotStride > 0
                           ? qMax(0, (w - m_controlBaseMinWidth) / m_controlSlotStride - 1)
                           : 0;
    for (int i = 0; i < m_customToolButtons.size(); ++i)
        m_customToolButtons.at(i)->setVisible(i < budget);
}

// N134：同步下发；失败走 OSD 与日志，日志只记 label 与错误码——不记命令原文
// （可能含凭据）
void MainWindow::runToolCommand(const QString &label, const QString &command) {
    const int err = m_controller->command(command);
    if (err == 0)
        return;
    OXBOW_LOG_WARNING() << "tool failed:" << label << "err =" << err;
    m_osd->show(tr("Failed to run tool \"%1\": %2").arg(label, MpvController::errorString(err)));
}

// N173：识别与查表唯一收口——未绑定、宿主缺位（首建早于宿主出生）、id 落空三态同形
std::optional<ScriptActionSpec::ScriptAction>
MainWindow::boundAction(const CustomTool &tool) const {
    const QString id = ScriptActionSpec::boundId(tool.command);
    if (id.isEmpty() || !m_scriptActions)
        return std::nullopt;
    return m_scriptActions->find(id);
}

// N173：普通工具不受宿主寿命影响；绑定条目落空即不渲染，在 create 后经重建出生
bool MainWindow::toolIsRenderable(const CustomTool &tool) const {
    if (ScriptActionSpec::boundId(tool.command).isEmpty())
        return true;
    const std::optional<ScriptActionSpec::ScriptAction> action = boundAction(tool);
    return action.has_value() && !action->hidden;
}

// N173：点击执行收口，三处出口统一走这里；callback 经 Bus::reply 回投，消息名脚本
// 自报、不套 oxbow-script-action: 前缀
void MainWindow::runTool(const CustomTool &tool) {
    if (ScriptActionSpec::boundId(tool.command).isEmpty()) {
        runToolCommand(tool.name, tool.command);
        return;
    }
    const std::optional<ScriptActionSpec::ScriptAction> action = boundAction(tool);
    if (!action || action->hidden)
        return;
    if (!action->command.isEmpty())
        runToolCommand(tool.name, action->command);
    if (!action->callback.isEmpty())
        m_scriptBus->reply(action->owner, action->callback, {action->id});
}

// N173：勾选 / 禁用态单点——未绑定与落空一律防御复位到默认态
void MainWindow::applyScriptActionState(QAction &action, const CustomTool &tool) {
    const std::optional<ScriptActionSpec::ScriptAction> scriptAction = boundAction(tool);
    if (scriptAction) {
        action.setCheckable(scriptAction->checkable);
        if (scriptAction->checkable)
            action.setChecked(scriptAction->checked);
        action.setEnabled(!scriptAction->disabled);
    } else {
        action.setEnabled(true);
        action.setCheckable(false);
    }
}

// N173：不重建动作、不跑 planKeys——那些是启动与对话框确定的全量重建路径的职责
void MainWindow::refreshToolActionStates() {
    const QList<CustomTool> &tools = m_toolMgr->tools();
    Q_ASSERT(m_toolActions.size() == tools.size());
    for (int i = 0; i < tools.size(); ++i)
        applyScriptActionState(*m_toolActions.at(i), tools.at(i));
}

// N135：menu-data 的 state → QAction——disabled 置灰、checked 原生勾选（菜单每次
// 展开重建，点击造成的瞬时翻转不留存）、未知值忽略。子菜单条目施加在其 menuAction
// 上，与命令条目同一条口径
static void applyMenuDataState(QAction &action, const QStringList &state) {
    action.setEnabled(!state.contains(QLatin1String("disabled")));
    if (state.contains(QLatin1String("checked"))) {
        action.setCheckable(true);
        action.setChecked(true);
    }
}

// N135：mpv menu-data 段的递归渲染。hidden 整条跳过（含子菜单）；separator 走
// 防重助手（前导 / 连续分隔线由此折叠）；带非空 submenu 的条目按子菜单渲染（填完
// 为空即摘除，避免空弹层；title 纯空白按坏数据跳过），否则按命令条目渲染（cmd
// 非空白才连接执行，空命令条目照常显示、点击无动作）。title 原样显示不转义 '&'，
// shortcut 字段完全忽略
void MainWindow::buildMpvMenuItems(QMenu &menu, const QList<MpvController::MenuDataItem> &items) {
    for (const MpvController::MenuDataItem &item : items) {
        if (item.state.contains(QLatin1String("hidden")))
            continue;
        if (item.type == QLatin1String("separator")) {
            appendMenuSeparator(menu);
            continue;
        }
        if (!item.submenu.isEmpty()) {
            if (item.title.trimmed().isEmpty()) // 坏数据：无标题的子菜单
                continue;
            QMenu *sub = menu.addMenu(item.title);
            applyMenuDataState(*sub->menuAction(), item.state);
            buildMpvMenuItems(*sub, item.submenu);
            if (sub->isEmpty()) {
                menu.removeAction(sub->menuAction());
                delete sub;
            }
            continue;
        }
        if (item.type == QLatin1String("submenu"))
            continue; // 坏数据：type 为 submenu 但 submenu 为空
        if (item.title.trimmed().isEmpty())
            continue;
        QAction *act = menu.addAction(item.title);
        applyMenuDataState(*act, item.state);
        if (!item.cmd.trimmed().isEmpty()) {
            connect(act, &QAction::triggered, this,
                    [this, label = item.title, cmd = item.cmd] { runToolCommand(label, cmd); });
        }
    }
}

void MainWindow::customizeTools() {
    // 替代形态内不进工具编辑（形态项恒显后菜单可达，此处兜住键位通路）
    if (isAlternatePlacement(placement()))
        return;
    CustomToolListDialog dlg(m_toolMgr->tools(), m_actions, m_scriptActions, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (!m_toolMgr->replaceTools(dlg.tools()))
        OXBOW_LOG_WARNING() << "failed to save custom tool list to ini";
    rebuildToolActions();       // 落盘失败时内存表仍生效，动作照常重建
    rebuildControlBarButtons(); // N168：落盘失败也按内存表重建
}

// N43：滤镜动态段——两个子菜单按 af / vf 现读重建，勾选态即启用位；无条目则该子菜单
// 禁用。填充挂父段（本段展开时一次建齐）：被禁用的子菜单永不展开，靠它自己翻转不了
// "从无滤镜到有滤镜"的启用态
void MainWindow::buildFilterSection(QMenu &parent) {
    auto build = [this](QMenu *menu, const QString &property) {
        const QList<FilterEntry> entries = m_controller->filterEntries(property);
        const int count = int(entries.size());
        for (int i = 0; i < count; ++i) {
            QAction *a = menu->addAction(FilterListWidget::entryDisplayText(entries[i].text));
            a->setCheckable(true);
            a->setChecked(entries[i].enabled);
            connect(a, &QAction::triggered, this,
                    [this, property, i] { toggleFilterEntry(property, i); });
        }
        menu->setEnabled(count > 0);
    };
    build(parent.addMenu(tr("Video Filters")), QStringLiteral("vf"));
    build(parent.addMenu(tr("Audio Filters")), QStringLiteral("af"));
}

// 点击条目：翻转启用位后整串重写——禁停位就是编译串上的 ! 前缀，与设置对话框
// 共用 compileEntries 一条写侧链路（不用 mpv 的 af/vf toggle 命令：那套语义是
// 运行期增删链上滤镜，会与 ! 位这一唯一启停真相分叉）。只改运行期属性，不写
// conf——持久配置的唯一写入口仍是设置对话框的 Apply
void MainWindow::toggleFilterEntry(const QString &property, int index) {
    QList<FilterEntry> entries = m_controller->filterEntries(property);
    if (index < 0 || index >= int(entries.size()))
        return; // 菜单弹出后链路被外部改动：按下标找不到对应条目则不动
    entries[index].enabled = !entries[index].enabled;
    m_controller->setProperty(property, FilterListWidget::compileEntries(entries));
}

// ---- N15：章节与书签 ----
void MainWindow::updateChapterSlider() {
    m_progressSlider->setDuration(m_duration);
    // N77 §2.3：标记查询收（正播身份，key），豁免分派在聚合器内
    const auto cur = playingEntity();
    const auto &marks = m_marks->marks(playingListUuid(), cur ? cur->key() : QString());
    QList<double> times;
    times.reserve(marks.size());
    for (const auto &m : marks)
        times.append(m.time);
    m_progressSlider->setMarkTimes(times);
}

void MainWindow::updateChapterMenuState() {
    // N56 §2.7：有无正播内容以正播实体为准（键非空即有），不再读 mpv 属性
    const bool hasFile = playingEntity() && m_duration > 0.0;
    if (auto *a = m_actions->action(ActionManager::Id::AddBookmark))
        a->setEnabled(hasFile);
}

// N119：章节 / 书签的命中判据单点（时间 / 类别 / 标题齐等）——构建时的勾选初值与菜单
// 可见期的逐 tick 回写同调此处，分写两处迟早分叉
static bool markHits(const MarkAggregator::Mark &hit, double time, bool isBookmark,
                     const QString &title) {
    return hit.time == time && hit.isBookmark == isBookmark && hit.title == title;
}

void MainWindow::updateChapterMenuChecked() {
    QMenu *menu = m_liveChapterMenu.data();
    if (!menu || !menu->isVisible())
        return; // 无活体 UI（尚未构建或右键弹层已毁），或菜单不可见
    // N77 §2.3：命中查询收（正播身份，key），豁免分派在聚合器内
    const auto cur = playingEntity();
    const auto hit = m_marks->hit(m_timePos, playingListUuid(),
                                  cur ? cur->key() : QString()); // std::optional<Mark>
    // 无 QActionGroup：逐条显式回写即互斥（命中者勾上，其余落下）
    for (QAction *act : menu->actions()) {
        if (!act->isCheckable())
            continue; // 两个登记动作不在命中面上
        const bool checked = hit.has_value() && markHits(*hit, act->data().toDouble(),
                                                         act->property("isBookmark").toBool(),
                                                         act->property("title").toString());
        act->setChecked(checked);
    }
}

void MainWindow::buildChapterSection(QMenu &target) {
    // N119：登记活体章节菜单——updateChapterMenuChecked 据此在菜单可见时逐 tick 跟随
    // 播放位置；右键弹层即建即毁，QPointer 自动归空
    m_liveChapterMenu = &target;
    const auto marksChapters = m_marks->chapters();
    // N56 §2.7：以当前内容为对象的取串点统一取正播实体——key 作书签仓键匹配（B15），
    // path 作跳转用的原始显示路径；无正播实体（停止态）两者为空，菜单只剩章节段。
    // N77 §2.3：书签读入口现取正播 tab 身份一并传入，豁免分派（本地合并 / 远端严格）
    // 在聚合器内，条目 Origin 逐组随条
    const auto playing = playingEntity();
    const QUuid curUuid = playingListUuid();
    const QString curKey = playing ? playing->key() : QString();
    const QString curDisplay = playing ? playing->path() : QString();
    // 书签经聚合器统一读入口（书签永不查重，即原始）
    const QList<MarkAggregator::Mark> bookmarkMarks = m_marks->bookmarks(curUuid, curKey);
    // 勾选初值按构建时刻现算（判据同出 markHits，至多一条勾上）
    const auto hit = m_marks->hit(m_timePos, curUuid, curKey);

    // 跳转目标 = 菜单构建时的当前文件（菜单条目语义上属于该文件）
    auto addSection = [&](const QList<MarkAggregator::Mark> &items) {
        for (const auto &it : items) {
            const QString text =
                QStringLiteral("[%1] %2").arg(Util::Time::formatTimeHMSms(it.time), it.title);
            QAction *a = target.addAction(text);
            a->setCheckable(true);
            a->setData(it.time);
            a->setProperty("isBookmark", it.isBookmark);
            a->setProperty("title", it.title);
            a->setChecked(hit.has_value() && markHits(*hit, it.time, it.isBookmark, it.title));
            const double t = it.time;
            // N54：书签条目带上来源走"回绑定列表"的跳转；N77：合并视图内各组来源
            // 不同，每条捕获自己组的来源，不再整文件取一次。章节条目属"当前文件的
            // 这一时刻"，恒在现有列表里解决，不传来源
            if (it.isBookmark) {
                const BookmarkManager::Origin origin = it.origin;
                connect(a, &QAction::triggered, this,
                        [this, curDisplay, t, origin] { jumpToBookmark(curDisplay, t, origin); });
            } else {
                connect(a, &QAction::triggered, this,
                        [this, curDisplay, t] { jumpToChapter(curDisplay, t); });
            }
        }
    };

    // 章节段列表（书签段已在聚合器返回处成形）
    QList<MarkAggregator::Mark> chapterMarks;
    for (const auto &c : marksChapters)
        chapterMarks.append({c.time, c.title, false, BookmarkManager::Origin()});

    // 去重：章节内部严格 == 已在聚合器 chapters 处理；此处仅分段显示，保持原序
    // 书签与章节同 time 时两段各显示自己那条（标记层已合并，菜单允许重复显示以区分
    // 来源），谁被勾由 markHits 定
    bool hasChapter = !chapterMarks.isEmpty();
    bool hasBookmark = !bookmarkMarks.isEmpty();

    if (hasChapter) {
        addSection(chapterMarks);
    }
    if (hasChapter && hasBookmark)
        target.addSeparator();
    if (hasBookmark) {
        addSection(bookmarkMarks);
    }
    if (hasChapter || hasBookmark)
        target.addSeparator();

    QAction *addAct = m_actions->action(ActionManager::Id::AddBookmark);
    QAction *editorAct = m_actions->action(ActionManager::Id::BookmarkEditor);
    if (addAct)
        target.addAction(addAct);
    if (editorAct)
        target.addAction(editorAct);

    updateChapterMenuState();
}

// N54：章节跳转。原 jumpToFileTime 函数体逐字沿用（改名 + 末尾四行收进
// fallbackPlayInDefaultTab，零行为变化）——章节语义本就是“当前文件的这一时刻”，
// 只能在手上现有的列表里解决，那套“先扫当前 tab、再扫播放 tab、末尾兜底默认 tab”
// 的扫描对它成立且无可替代
void MainWindow::jumpToChapter(const QString &path, double time) {
    if (path.isEmpty())
        return;
    // 查当前激活列表。N56 §2.5：键级判等经实体自己的 matches 出口——形态漂移
    // （大小写 / 分隔符）仍认得出同一条内容（N30），外部不假设键的形态
    auto findInTab = [&](int tabIdx) -> int {
        if (tabIdx < 0 || tabIdx >= m_playlist->count())
            return -1;
        const PlaylistEntity::List entities = m_playlist->queueEntitiesOf(tabIdx);
        for (int i = 0; i < int(entities.size()); ++i)
            if (entities.at(i) && entities.at(i)->matches(path))
                return i;
        return -1;
    };
    const int curIdx = m_playlist->currentIndex();
    const int playingIdx = m_playlist->playingTabIndex();
    int targetTab = -1;
    int targetRow = -1;
    int r = findInTab(curIdx);
    if (r >= 0) {
        targetTab = curIdx;
        targetRow = r;
    } else {
        r = findInTab(playingIdx);
        if (r >= 0 && playingIdx != curIdx) {
            targetTab = playingIdx;
            targetRow = r;
        }
    }
    if (targetTab >= 0) {
        // 复用既有播放路径
        if (targetTab == playingIdx) {
            // 同项就地 seek 保持暂停态；换条恢复播放，进度走挂起 seek
            locateInQueue(targetRow, time, targetRow != m_playlistPos);
        } else {
            // 跨列表跳转：复用 onPlayRequested 整表载入（与双击条目同路径）
            const PlaylistEntity::List entities = m_playlist->queueEntitiesOf(targetTab);
            m_playlist->markPlayingTab(targetTab);
            m_playlist->requestTab(targetTab); // N19：忙时排队
            onPlayRequested(entities, targetTab, targetRow, time);
        }
        return;
    }
    // 复用“打开文件”逻辑：清空默认列表后推入新文件并跳转
    fallbackPlayInDefaultTab(path, time);
}

// N54 §2.2：书签跳转。只认书签自带的身份；N77 §2.4：目标在位 ⇒ 原样发请求（先记
// 源组）；否则 nil 与"真列表已删"并入同一分流——本地过户落默认组后按既有请求路径走
// （播放入口同路），远端不过户、弹窗中止。不再有"先在别的列表里找一把"的扫描
void MainWindow::jumpToBookmark(const QString &path, double time,
                                const BookmarkManager::Origin &origin) {
    if (path.isEmpty())
        return;
    // 第 1 步·本地缺失闸门：文件不在磁盘上，两条路都放不出来，直接说明并终止——
    // 不切 tab、不加载列表、不回退（判据与书签失效清理同源，Util::Url::isMissingLocal）
    if (Util::Url::isMissingLocal(path)) {
        warnBookmarkJump(tr("The bookmarked file no longer exists on disk."), path, QString());
        return;
    }
    const QString key = Util::Url::key(path);
    // 主判据是书签承诺的归属。真列表在位 ⇒ 回绑该列表与层（现状语义），先记源组
    const bool targetAlive = origin.isValid() && m_listRegistry->find(origin.listUuid);
    if (targetAlive) {
        PlaylistWidget::LevelJump req;
        req.itemKey = key;
        req.time = time;
        req.listUuid = origin.listUuid;
        req.levelIds = origin.levelIds;
        m_jumpSourceGroup = {origin.listUuid, key};
        m_playlist->requestLevelItemJump(req);
        return;
    }
    // N77 §2.4/§2.5：本地 ⇒ 源组过户（默认组恒在位，过户源恒非默认），随后按默认组
    // 走既有请求路径——过户组自此与原生默认组无异，播放入口也同路：项已在默认 tab
    // 队列根层 ⇒ onLevelItemReady 原样复用（同队列只 seek / 切条目，默认 tab 内容
    // 不动）；不在 ⇒ onLevelItemFailed 默认支补项播。远端 ⇒ 不过户，弹窗中止——归属
    // 纪律而非可播性判断（N55 §3.4 同调），nil 远端组同样到此（不再走"与默认同路"）
    if (Util::Url::isLocal(path)) {
        m_bookmarkMgr->transferToDefault(origin.listUuid, key);
        PlaylistWidget::LevelJump req;
        req.itemKey = key;
        req.time = time;
        req.listUuid = kDefaultListUuid;
        req.levelIds = m_playlist->queueRootIdsOf(0);
        m_jumpSourceGroup = {kDefaultListUuid, key};
        m_playlist->requestLevelItemJump(req);
        return;
    }
    warnBookmarkJump(tr("The playlist this bookmark belongs to no longer exists."), path,
                     QString());
}

// N54 §2.2 第 3 步：命中即播，三档全走既有出口（与 jumpToChapter 的三档同一形状）。
// widget 已把目标层换入前台（不变式：目标列表的显示层 == req.levelIds），故新队列直取
// 当前层出口；entityIndex 是实体序，即 mpv playlist-pos 语义；tabIndex 是视图在发射
// 时刻由 req.listUuid 现换算的坐标（N57 §2.8），本槽是它唯一的消费者
void MainWindow::onLevelItemReady(const PlaylistWidget::LevelJump &req, int tabIndex,
                                  int entityIndex) {
    // N77 §2.3：展示解析改按组——（源组，itemKey）取 displayPath（自含凭据串与干净
    // 身份同键异展，按组取才无歧义）
    const QString path = m_bookmarkMgr->displayPath({m_jumpSourceGroup.listUuid, req.itemKey});
    const bool sameQueue = tabIndex == m_playlist->playingTabIndex() &&
                           req.levelIds == m_playlist->queueRootIdsOf(tabIndex);
    if (sameQueue) {
        // 内容基准没变，重推会重载文件、重开转接流并造成可听中断——同队列内只切条目
        locateInQueue(entityIndex, req.time, entityIndex != m_playlistPos);
        return;
    }
    m_playlist->markPlayingTab(tabIndex); // 队列根在此重锚到该层（N45 §2.1）
    m_playlist->requestTab(tabIndex);
    onPlayRequested(m_playlist->currentLayerEntitiesOf(tabIndex), tabIndex, entityIndex, req.time);
}

// N54 §2.2 第 4 步 + §2.5 + N55 §3.4：失败策略按三件原料分流——req.listUuid 是否
// 保留身份、JumpFailure 是哪一档、Util::Url::isLocal（三件原料本槽本来就都有，
// 不需要任何新载荷）。归属默认列表的失败支：默认 tab 的根层内容只存在于层缓存、
// 其删除点只有清扫一处 ⇒ "目标层恒已加载"，ListGone 与 LevelLoadFailed 在默认 tab
// 上实际不可达，"定位失败"等价于"这项不在默认 tab 里"——本地补项播（现状），远端
// 的直接形态（含凭据快照，§2.7 落盘的那份）同样补项播：P10 的解，书签承诺的
// "把这一项送回默认列表"在此兑现。真列表在位但该层失败 / 该层中无指定文件：本地项
// 在磁盘上，落默认 tab 必然可播，静默回退；远端项回不去所属列表就没有可靠的播放
// 形态（N52 的转接 URI 依赖所属列表的端点），故一律弹窗中止并按档说准原因，
// 不做注定失败的尝试
void MainWindow::onLevelItemFailed(const PlaylistWidget::LevelJump &req,
                                   PlaylistWidget::JumpFailure why, const QString &detail) {
    // N77 §2.3：展示解析改按组——（源组，itemKey）取 displayPath
    const QString path = m_bookmarkMgr->displayPath({m_jumpSourceGroup.listUuid, req.itemKey});
    if (req.listUuid == kDefaultListUuid) {
        fallbackPlayInDefaultTab(path, req.time);
        return;
    }
    if (Util::Url::isLocal(path)) {
        fallbackPlayInDefaultTab(path, req.time);
        return;
    }
    QString reason;
    switch (why) {
    case PlaylistWidget::JumpFailure::ListGone:
        reason = tr("The playlist this bookmark belongs to no longer exists.");
        break;
    case PlaylistWidget::JumpFailure::LevelLoadFailed:
        // 正文不提"层级 / 层"这类内部概念（用户视角只有"这个列表打不开"）；detail 是
        // 提供者回传的原文（widget 只在本类失败时填），交 warnBookmarkJump 进正文之外
        reason = tr("Failed to load the playlist.");
        break;
    case PlaylistWidget::JumpFailure::ItemNotFound:
        reason = tr("The bookmarked item could not be found in its playlist.");
        break;
    }
    warnBookmarkJump(reason, path, detail);
}

// 把单个文件作为会话镜像推入默认 tab（默认 tab 不落盘、可随时被替换）。
// N54：唯一调用方是书签跳转的两条兜底（本地项回退、章节跳转扫不到时的旧路径）。
// N56 §2.7：setDefaultTabFiles 回传实体表，播放入口改传实体表
void MainWindow::fallbackPlayInDefaultTab(const QString &path, double time) {
    const PlaylistEntity::List entities = m_playlist->setDefaultTabFiles({path});
    m_playlist->markPlayingTab(0);
    m_playlist->requestTab(0); // N19：忙时排队
    onPlayRequested(entities, 0, 0, time);
}

// N54：书签跳转的报错出口。正文恒为一句人话（不含"层级"这类内部词），文件路径与
// 提供者回传的原文进 informativeText——长 URL 不挤进正文（破版），排查信息也不丢
void MainWindow::warnBookmarkJump(const QString &reason, const QString &path,
                                  const QString &detail) {
    QStringList info;
    if (!path.isEmpty())
        info << path;
    if (!detail.isEmpty())
        info << detail;
    QMessageBox box(QMessageBox::Warning, tr("Bookmark Jump"), reason, QMessageBox::Ok, this);
    if (!info.isEmpty())
        box.setInformativeText(info.join(QLatin1Char('\n')));
    box.exec();
}

void MainWindow::ensureBookmarkEditor() {
    if (m_bookmarkEditor) {
        m_bookmarkEditor->show();
        m_bookmarkEditor->raise();
        return;
    }
    // N16：传入当前播放文件使编辑器打开即聚焦该文件（若存在书签）。
    // N56 §2.7：键取正播实体，不再读 mpv 属性；N77 §2.3：聚焦改传组（正播身份 +
    // key），无正播不聚焦
    const auto cur = playingEntity();
    BookmarkManager::Group focusGroup;
    if (cur)
        focusGroup = {playingListUuid(), cur->key()};
    m_bookmarkEditor = new BookmarkEditorDialog(
        m_bookmarkMgr,
        [this](const QString &p, double t, const BookmarkManager::Origin &origin) {
            jumpToBookmark(p, t, origin); // N54：来源由对话框按选中项的键现取后随行
        },
        // N57 §2.6：一个出口同时供"叫什么名字"与"还在不在"（对话框就地派生存活判据），
        // 按身份直查注册表——名字住列表对象，改名即刻生效，不经视图反查 tab
        [this](const QUuid &listUuid) { return m_listRegistry->nameOf(listUuid); }, focusGroup,
        this);
    m_bookmarkEditor->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(m_bookmarkEditor, &QObject::destroyed, this, [this] { m_bookmarkEditor = nullptr; });
    // N66 §二-9：同设置对话框——关闭重评由 PopupCloseWatch 统一兜住，不单独连线
    m_bookmarkEditor->show();
}

// N56 §2.7：正播实体——凡"以当前内容为对象"的书签 / 聚合器 / OSD / duration 读点
// 统一经此取实体，不再读 mpv 属性。正播实体 = 播放 tab 队列根层第 m_playlistPos 项
// （镜像与 mpv 恒一致）；坐标对（playingTabIndex, m_playlistPos）在此收口，
// playlist-pos 的真相源是本类镜像。返回空 Ptr 即无正播（停止态 / 镜像未就位）
PlaylistEntity::Ptr MainWindow::playingEntity() const {
    if (m_playlistPos < 0)
        return nullptr;
    return m_playlist->playingEntityOf(m_playlist->playingTabIndex(), m_playlistPos);
}

// 行号现读、不取镜像：调用点拿着的是事件载荷（某条串 / 某次推送），镜像可能已随
// mpv 换行而前移，两者不同拍即认错条目。tab 同样现读，与 playingEntity 共用一条坐标对
PlaylistEntity::Ptr MainWindow::livePlayingEntity() const {
    const int pos = int(m_controller->propertyInt64(QStringLiteral("playlist-pos"), -1));
    if (pos < 0)
        return nullptr;
    return m_playlist->playingEntityOf(m_playlist->playingTabIndex(), pos);
}

QUuid MainWindow::playingListUuid() const {
    if (const Playlist *playing = m_playlist->listOf(m_playlist->playingTabIndex()))
        return playing->uuid();
    return {};
}

void MainWindow::onAddBookmark() {
    // N76 §2.1：书签的存储串恒为身份串（entity->path()）。真列表直接形态从此存干净
    // 身份，提供者注入的凭据退出书签 INI（N55 §2.7"下发形态落盘"的口径废止）——回跳
    // 真列表后由提供者以当前凭据现算重铸，快照陈旧一类失败面（改密码后 401）随之消失。
    // 默认归属项（收编重造 / 命令行 / 手工）StaticProvider 恒等下发，path() 与下发串
    // 同值，自含串照旧。键侧不受影响（BookmarkManager 内部归一为键，Util::Url::key
    // 先剥凭据——存储串换干净身份后同一内容的键不变），展示保原样（大小写/分隔符，B15）
    const auto entity = playingEntity();
    if (!entity)
        return;
    // N55 §2.7 / N76 §2.1：拒收分支保持——判据落在下发形态上（现算一次 playUrl()，
    // 仅作判据用；转接项的 path() 是干净身份、不带协议前缀，判据落不到身份串上）：
    // 形态带 oxbow:// 且正播 tab 是默认列表 ⇒ 拒收——那条 URI 的端点是会话内的，
    // 跨会话必死，它本来就不该有书签（N76 §2.2 后，默认 tab 里唯一可能播着 oxbow://
    // 的项就是收编来的转接项）。此处"归属"取书签承诺的归属（正播 tab 的列表，即
    // 下面 origin 的算法），不是实体的 m_ownerUuid——N55 变更记录 2 的钉定，N76 维持。
    // 拒收时经 m_osd->show 给一条失败提示（与成功那条同一通道、同一强度——用户按了键
    // 就得当场听到回音，静默早退等于没响应），不调 addBookmark、不发成功 OSD
    if (StreamTransit::isTransitUri(entity->playUrl())) {
        const int playingTab = m_playlist->playingTabIndex();
        const Playlist *playing = m_playlist->listOf(playingTab);
        if (!playing || playing->uuid() == kDefaultListUuid) {
            m_osd->show(tr("This item does not support bookmarks."));
            return;
        }
    }
    // N105 §6：无身份条目拒收——空 path 行（loadfile "" 经回显收编落 UnknownEntity）
    // 的 key 为空串，书签跳转对空串首行早退、失效清理对空串全放行，落 INI 即死账目。
    // 插件不主动写入异常数据：走既有文案回音，不调 addBookmark、不发成功 OSD
    if (entity->path().isEmpty()) {
        m_osd->show(tr("This item does not support bookmarks."));
        return;
    }
    // N124：stdin 是一次性数据流，回跳不可兑现
    if (Util::Url::isMpvStdin(entity->path())) {
        m_osd->show(tr("This item does not support bookmarks."));
        return;
    }
    const QString rawPath = entity->path();
    const QString curKey =
        entity->key(); // 归一化键，与 jumpToBookmark 的显示串形参同名异物，改名防混
    const double t = m_timePos;
    // 自动命名：取"本文件既有书签名的最大序号 +1"，与播放列表自动命名共用同一份算法
    // （Util::nextSequenceNumber）。原实现找的是"第一个空号"——已有 Bookmark 1 与 3 时
    // 会补出 2，删掉中间一条后新条目又能复用其号，序号不随时间单调、读不出先后。
    // 作用域仍是"本文件的书签集"（各文件各自从 1 起属既有语义，本轮不动）。
    // N77 §2.3：取号与显示同口径——本地按合并视图取号（命名空间不分组，接受历史
    // 重名），远端组内取号，豁免分派在聚合器内
    QStringList titles;
    for (const auto &m : m_marks->bookmarks(playingListUuid(), curKey))
        titles << m.title;
    const QString title = tr("Bookmark %1").arg(Util::nextSequenceNumber(tr("Bookmark "), titles));
    // N54：来源 = 播放 tab 的列表身份 + 其队列根层 id 序列。此刻正播项必在播放 tab 的
    // 队列根层（凡 mpv 侧语义一律在队列根层上工作，N45 §2.4.2），所以"这条书签在哪一层"
    // 是现成且无歧义的，无需推断。
    // N57 §2.5（P3 修复，随守卫删除生效）：默认 tab 出生的书签**不再记空身份**——默认
    // 列表带恒定保留身份 kDefaultListUuid，于是这类书签不再被 removeInvalid 当数据异常
    // 清除，回跳按身份命中默认列表、换算到 tab 0、在其队列根层定位。"归属默认列表"由此
    // 是一个真实身份，既不在 uuid 命名空间里塞哨兵，也不另设显式编码位
    const int playingTab = m_playlist->playingTabIndex();
    BookmarkManager::Origin origin;
    if (const Playlist *playing = m_playlist->listOf(playingTab))
        origin = {playing->uuid(), m_playlist->queueRootIdsOf(playingTab)};
    m_bookmarkMgr->addBookmark(rawPath, t, title, origin);
    m_osd->show(tr("Bookmark added: [%1] %2").arg(Util::Time::formatTimeHMSms(t), title));
}

void MainWindow::closeEvent(QCloseEvent *event) {
    // N91：窗口不随关闭钮消失（见下方 ignore 的理由），退出区间内它照常可点，故只认第一次
    // 关闭——重复请求不再落盘、不再重发 quit
    if (m_closing) {
        event->ignore();
        return;
    }
    m_closing = true;
    setWindowTitle(tr("Closing…")); // 退出区间的可见反馈（idleActive 与切条目的标题回刷已被挡）
    // N66 §二-2：全屏态先无条件收回原位再进入退出生序——把对象树恢复成既有形状
    // （N57 纪律：重挂改变子对象删除次序，不留到 ~MainWindow）。播放列表可见性
    // 属窗口态真相，saveSettings 读真相成员，不受重挂影响。全屏关闭 = 退出程序
    if (fullscreen()) {
        setOverlayShown(Overlay::ControlBar, false);
        setOverlayShown(Overlay::Playlist, false);
        setOverlayShown(Overlay::TitleBar, false); // N156：第三浮窗同批收，否则常驻屏顶
        restoreOriginalParent(m_bottomBar);
        restoreOriginalParent(m_playlist);
        // 自绘条随全屏浮窗走，须挂回；装饰归系统的形态没有这一宿主
        if (m_titleBarOverlay)
            restoreOriginalParent(m_titleBar);
    }
    saveSettings();
    // mpv 是宿主进程：关闭 GUI 时让 mpv 一并退出。命令走异步通道（GUI 线程不等核心），
    // 且此处 ignore 而非 accept：窗口须保持 mapped 到 vo 拆完，提前 unmap 会让 Mesa 的
    // swap_buffers 永远等不到 Present 事件，vo 线程卡死、核心拆解随之挂住。
    // 事件循环的出口只有 onMpvShutdown 收到 SHUTDOWN 那一路
    m_controller->commandAsync({QStringLiteral("quit")});
    event->ignore();
}
