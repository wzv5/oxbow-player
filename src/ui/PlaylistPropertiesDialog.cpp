#include "pch.h"

#include "ui/PlaylistPropertiesDialog.h"

#include "MediaInfoHelper.h"
#include "Util.h"
#include "ui/AppearanceManager.h"

// 求值结果载体：FileMeta（实体头自带）+ 媒体信息聚合（MediaInfoHelper）
struct PlaylistPropertiesDialog::PropResult {
    FileMeta fm;
    MediaInfoHelper::Data mm;
};

PlaylistPropertiesDialog::~PlaylistPropertiesDialog() = default;

// 共用外壳：只读文本框呈现
void PlaylistPropertiesDialog::buildShell() {
    setWindowTitle(tr("Properties"));
    m_view = new QTextEdit(this);
    m_view->setReadOnly(true);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setLineWrapMode(QTextEdit::NoWrap);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->addWidget(m_view);
}

// 实体路径
PlaylistPropertiesDialog::PlaylistPropertiesDialog(QWidget *parent,
                                                   const PlaylistEntity::Ptr &entityPtr)
    : QDialog(parent), m_entity(entityPtr) {
    const PlaylistEntity &entity = *m_entity;
    m_needFileMeta = entity.needsMeta(MetaCategory::File);
    m_needMediaMeta = entity.needsMeta(MetaCategory::Media);
    m_result = std::make_shared<PropResult>();
    if (const FileMeta *c = entity.cachedFileMeta())
        m_result->fm = *c;
    if (const PlaylistEntity::MediaMeta *c = entity.cachedMediaMeta())
        m_result->mm = *c;
    buildShell();

    // 两类都无需取数（不可算或已有值含注入）：同步出框，无异步无信号
    if (!m_needFileMeta && !m_needMediaMeta) {
        renderDocument(m_result.get(), /*pending=*/false);
        return;
    }

    // pending 占位 → 异步求值 → 注入写回 → 重渲染
    renderDocument(nullptr, /*pending=*/true);

    // 关闭对话框仅置关闭旗即返回；后台任务跑完结果自然丢弃，不写缓存、不触碰 GUI。
    // 任务体只捕获副本，不捕获 this
    m_closed = std::make_shared<std::atomic_bool>(false);
    connect(this, &QDialog::finished, this, [closed = m_closed] { closed->store(true); });

    auto *watcher = new QFutureWatcher<void>(this); // parent = 对话框：随框销毁
    // finished 与下方补判一律 QueuedConnection 投递，确保外部 metadataCommitted 连接
    // 在 exec() 之前就位；重复投递由已处理旗挡下
    connect(watcher, &QFutureWatcher<void>::finished, this,
            &PlaylistPropertiesDialog::onEvalFinished, Qt::QueuedConnection);
    watcher->setFuture(QtConcurrent::run([ent = m_entity, result = m_result, closed = m_closed,
                                          needFileMeta = m_needFileMeta,
                                          needMediaMeta = m_needMediaMeta](QPromise<void> &) {
        if (needFileMeta)
            result->fm = ent->evalFileMeta(); // 关闭不中断，结果丢弃
        if (needMediaMeta && !closed->load())
            result->mm = ent->evalMediaMeta();
    }));
    // 任务可能在 setFuture 之前就跑完（池线程空闲 + 任务极短），Qt 是否补发 finished
    // 无文档保证——立即补判一次；已处理旗保证双跑无害
    if (watcher->isFinished())
        QMetaObject::invokeMethod(this, &PlaylistPropertiesDialog::onEvalFinished,
                                  Qt::QueuedConnection);
}

// GUI 线程续作
void PlaylistPropertiesDialog::onEvalFinished() {
    if (m_handled)
        return;
    if (m_closed->load())
        return; // 关闭即取消：结果静默丢弃，不写回、不重渲染
    m_handled = true;
    // 实体缓存只在 GUI 线程写；失败（空值）同样入缓存，不再重试
    if (m_needFileMeta)
        m_entity->setFileMeta(m_result->fm);
    if (m_needMediaMeta)
        m_entity->setMediaMeta(m_result->mm);
    emit metadataCommitted();
    // 未求值的那一类仍是发起时装填的缓存值
    renderDocument(m_result.get(), /*pending=*/false);
}

// 渲染器：按给定值构建整篇内容（pending 时只放已有值 + 占位）
void PlaylistPropertiesDialog::renderDocument(const PropResult *r, bool pending) {
    const PlaylistEntity &entity = *m_entity;
    const FileMeta fm = r ? r->fm : FileMeta{};
    const MediaInfoHelper::Data *mi = r ? &r->mm : nullptr;
    const qint64 totalSize = fm.size.has_value() ? *fm.size : 0;

    auto timeText = [](const QDateTime &dt) {
        return dt.isValid() ? dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
    };

    struct Row {
        QString prop;
        QString value;
    };

    // '\t' 制表对齐两列、整篇可划选复制；不自动换行，超宽由水平滚动条承接。
    // 分组以小号灰色标题行区隔
    m_view->clear();
    { // 键列统一停靠宽度；clear 后重设（文档默认选项不随 clear 保留）
        QTextOption opt = m_view->document()->defaultTextOption();
        opt.setTabStopDistance(100.0);
        m_view->document()->setDefaultTextOption(opt);
    }
    QTextCursor cur(m_view->document());
    // 配色与播放列表三色体系对齐：属性名=正播项蓝、属性值=普通未选灰、组标题浅灰；
    // 随主题派生（构建期现取，无跟随接线）
    QTextCharFormat nameFmt;
    nameFmt.setForeground(AppearanceManager::accentColor(m_view->palette()));
    QTextCharFormat valueFmt;
    valueFmt.setForeground(AppearanceManager::propValueForeground(m_view->palette()));
    QTextCharFormat headFmt; // 分组标题：浅灰
    headFmt.setForeground(AppearanceManager::groupHeadForeground(m_view->palette()));

    auto appendRow = [&cur, &nameFmt, &valueFmt](const Row &row) {
        cur.setCharFormat(nameFmt);
        cur.insertText(row.prop + QStringLiteral(":"));
        cur.setCharFormat(valueFmt);
        cur.insertText(QStringLiteral("\t"));
        cur.insertText(row.value);
        cur.insertBlock();
    };
    auto appendGroup = [&](const QString &title, const QList<Row> &groupRows) {
        if (groupRows.isEmpty())
            return;
        if (!cur.atStart())
            cur.insertBlock();
        cur.setCharFormat(headFmt);
        cur.insertText(title, headFmt);
        cur.insertBlock();
        for (const Row &r2 : groupRows)
            appendRow(r2);
    };

    // 格式化辅助：空格版
    auto formatKHzSpaced = [](int sr) -> QString {
        QString s = QString::number(sr / 1000.0, 'f', 1);
        if (s.contains(QLatin1Char('.'))) {
            while (s.endsWith(QLatin1Char('0')))
                s.chop(1);
            if (s.endsWith(QLatin1Char('.')))
                s.chop(1);
        }
        return s + QStringLiteral(" kHz");
    };
    auto formatFpsSpaced = [](double fps) -> QString {
        QString s = QString::number(fps, 'f', 2);
        if (s.contains(QLatin1Char('.'))) {
            while (s.endsWith(QLatin1Char('0')))
                s.chop(1);
            if (s.endsWith(QLatin1Char('.')))
                s.chop(1);
        }
        return s + QStringLiteral(" fps");
    };
    auto formatKbpsSpaced = [](qint64 bps) -> QString {
        return QString::number((bps + 500) / 1000) + QStringLiteral(" kbps");
    };
    // 常规组：路径 / 大小 / 创建 / 修改走实体 fileMeta；文件格式 / 总时长走 mediaMeta
    QList<Row> general;
    // File Path 走显示出口（剥凭据）
    general.append({tr("File Path"), entity.displayUrl()});
    // File Name 是名称类排序键的取值，Display Name 是列表行显示名；远端表上二者可不同，
    // 此两行是唯一核对面；值为空则省略
    if (!entity.fileName().isEmpty())
        general.append({tr("File Name"), entity.fileName()});
    if (!entity.title().isEmpty())
        general.append({tr("Display Name"), entity.title()});
    if (mi && !mi->format.isEmpty())
        general.append({tr("Format"), mi->format});
    if (totalSize > 0)
        general.append({tr("File Size"), Util::formatFileSize(totalSize)});
    if (fm.created.has_value()) {
        const QString t = timeText(*fm.created);
        if (!t.isEmpty())
            general.append({tr("Created"), t});
    }
    if (fm.modified.has_value()) {
        const QString t = timeText(*fm.modified);
        if (!t.isEmpty())
            general.append({tr("Modified"), t});
    }
    if (mi && mi->duration.has_value())
        general.append({tr("Duration"), Util::Time::formatTimeHMS(*mi->duration)});

    // 流"大小"格式化："1.23 GB (82%)"，百分比相对文件总大小
    auto formatStreamSize = [&](qint64 sz, qint64 filesize) -> QString {
        if (sz <= 0)
            return {};
        const QString sizeStr = Util::formatFileSize(sz);
        if (filesize <= 0)
            return sizeStr;
        const int pct = int(double(sz) / double(filesize) * 100.0 + 0.5);
        return QStringLiteral("%1 (%2%)").arg(sizeStr).arg(pct);
    };

    // 流分组：依次遍历实体媒体元数据 streams，按 kind 分桶
    auto buildVideoRows = [&](const MediaInfoHelper::Stream &t) -> QList<Row> {
        QList<Row> rows;
        if (t.isDefault)
            rows.append({tr("Default"), tr("Yes")});
        if (!t.title.isEmpty())
            rows.append({tr("Title"), t.title});
        if (!t.language.isEmpty())
            rows.append({tr("Language"), t.language});
        if (!t.codec.isEmpty())
            rows.append({tr("Codec"), t.codec});
        if (t.width > 0 && t.height > 0)
            rows.append({tr("Resolution"), QStringLiteral("%1 x %2").arg(t.width).arg(t.height)});
        if (t.frameRate > 0.0)
            rows.append({tr("Frame Rate"), formatFpsSpaced(t.frameRate)});
        if (t.bitrate > 0)
            rows.append({tr("Bitrate"), formatKbpsSpaced(t.bitrate)});
        const QString sizeStr = formatStreamSize(t.streamSize, totalSize);
        if (!sizeStr.isEmpty())
            rows.append({tr("Size"), sizeStr});
        return rows;
    };
    auto buildAudioRows = [&](const MediaInfoHelper::Stream &t) -> QList<Row> {
        QList<Row> rows;
        if (t.isDefault)
            rows.append({tr("Default"), tr("Yes")});
        if (!t.title.isEmpty())
            rows.append({tr("Title"), t.title});
        if (!t.language.isEmpty())
            rows.append({tr("Language"), t.language});
        if (!t.codec.isEmpty())
            rows.append({tr("Codec"), t.codec});
        if (t.channelCount > 0)
            rows.append({tr("Channels"), QString::number(t.channelCount)});
        if (t.sampleRate > 0)
            rows.append({tr("Sample Rate"), formatKHzSpaced(t.sampleRate)});
        if (t.bitrate > 0)
            rows.append({tr("Bitrate"), formatKbpsSpaced(t.bitrate)});
        const QString sizeStr = formatStreamSize(t.streamSize, totalSize);
        if (!sizeStr.isEmpty())
            rows.append({tr("Size"), sizeStr});
        return rows;
    };
    auto buildTextRows = [&](const MediaInfoHelper::Stream &t) -> QList<Row> {
        QList<Row> rows;
        if (t.isDefault)
            rows.append({tr("Default"), tr("Yes")});
        if (!t.title.isEmpty())
            rows.append({tr("Title"), t.title});
        if (!t.language.isEmpty())
            rows.append({tr("Language"), t.language});
        if (!t.codec.isEmpty())
            rows.append({tr("Codec"), t.codec});
        const QString sizeStr = formatStreamSize(t.streamSize, totalSize);
        if (!sizeStr.isEmpty())
            rows.append({tr("Size"), sizeStr});
        return rows;
    };

    QList<QList<Row>> videos, audios, texts;
    if (mi) {
        for (const auto &s : mi->streams) {
            switch (s.kind) {
            case MediaInfoHelper::Stream::Kind::Video:
                videos.append(buildVideoRows(s));
                break;
            case MediaInfoHelper::Stream::Kind::Audio:
                audios.append(buildAudioRows(s));
                break;
            case MediaInfoHelper::Stream::Kind::Text:
                texts.append(buildTextRows(s));
                break;
            default:
                break;
            }
        }
    }

    // 标签组：标题 / 专辑 / 作者 / 发行时间
    QList<Row> tags;
    if (mi && !mi->title.isEmpty())
        tags.append({tr("Title"), mi->title});
    if (mi && !mi->album.isEmpty())
        tags.append({tr("Album"), mi->album});
    if (mi && !mi->performer.isEmpty())
        tags.append({tr("Author"), mi->performer});
    if (mi && mi->recordedDate.isValid())
        tags.append({tr("Released"), timeText(mi->recordedDate)});

    appendGroup(tr("General"), general);
    for (int i = 0; i < videos.size(); ++i)
        appendGroup(tr("Video #%1").arg(i + 1), videos[i]);
    for (int i = 0; i < audios.size(); ++i)
        appendGroup(tr("Audio #%1").arg(i + 1), audios[i]);
    for (int i = 0; i < texts.size(); ++i)
        appendGroup(tr("Subtitle #%1").arg(i + 1), texts[i]);
    appendGroup(tr("Tags"), tags);

    // 章节组：每章节一行 `[hh:mm:ss.zzz] 标题`；媒体信息不可用时不显示
    if (mi && !mi->chapters.isEmpty()) {
        if (!cur.atStart())
            cur.insertBlock();
        cur.setCharFormat(headFmt);
        cur.insertText(tr("Chapters"), headFmt);
        cur.insertBlock();
        for (const auto &c : mi->chapters) {
            cur.setCharFormat(valueFmt);
            cur.insertText(QStringLiteral("["));
            cur.setCharFormat(nameFmt);
            cur.insertText(Util::Time::formatTimeHMSms(c.timeSeconds));
            cur.setCharFormat(valueFmt);
            cur.insertText(QStringLiteral("]\t") + c.title);
            cur.insertBlock();
        }
    }

    // pending 占位：空一行后显示"正在读取元数据"（完成后整篇重渲染即移除）
    if (pending) {
        if (!cur.atStart())
            cur.insertBlock();
        cur.setCharFormat(valueFmt);
        cur.insertText(tr("Reading metadata..."));
        cur.insertBlock();
    }

    // 光标归位到文档开头，避免打开时选区残留
    m_view->setTextCursor(QTextCursor(m_view->document()));

    // 尺寸适配按当前内容行数重估（pending 占位行数少，先小后大可接受）
    int lineCount = general.size() + videos.size() + audios.size() + texts.size() + tags.size() + 8;
    for (const auto &g : videos)
        lineCount += g.size() + 2;
    for (const auto &g : audios)
        lineCount += g.size() + 2;
    for (const auto &g : texts)
        lineCount += g.size() + 2;
    if (mi && !mi->chapters.isEmpty())
        lineCount += mi->chapters.size() + 1; // 组标题 + 每章节一行
    if (pending)
        lineCount += 2; // 空行 + "正在读取元数据"占位行
    resize(520, qMin(lineCount * 22 + 40, 600));
}

// 容器路径：数据枚举时已齐，无异步求值、无 pending 态、无媒体流分组；
// 渲染视觉语言与实体路径一致（只读文本框、制表对齐、三色体系取前两色），数据逻辑独立
void PlaylistPropertiesDialog::renderContainerDocument(const PlaylistProvider::Container &container,
                                                       const QString &fallbackPath) {
    auto timeText = [](const QDateTime &dt) {
        return dt.isValid() ? dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
    };

    struct Row {
        QString prop;
        QString value;
    };
    QList<Row> rows;
    rows.append({tr("Name"), container.title});
    // path 缺失回退相对路径，两者皆空才省略
    const QString path = !container.path.isEmpty() ? container.path : fallbackPath;
    if (!path.isEmpty())
        rows.append({tr("Path"), path});
    if (container.meta) {
        if (container.meta->created.has_value()) {
            const QString t = timeText(*container.meta->created);
            if (!t.isEmpty())
                rows.append({tr("Created"), t});
        }
        if (container.meta->modified.has_value()) {
            const QString t = timeText(*container.meta->modified);
            if (!t.isEmpty())
                rows.append({tr("Modified"), t});
        }
    }
    // 大小行一律不显示：目录大小无统计意义，WebDAV 恒未知

    m_view->clear();
    { // 键列统一停靠宽度（与实体路径同值）
        QTextOption opt = m_view->document()->defaultTextOption();
        opt.setTabStopDistance(100.0);
        m_view->document()->setDefaultTextOption(opt);
    }
    QTextCursor cur(m_view->document());
    // 配色与实体路径一致：属性名蓝、属性值灰；随主题派生（构建期现取）
    QTextCharFormat nameFmt;
    nameFmt.setForeground(AppearanceManager::accentColor(m_view->palette()));
    QTextCharFormat valueFmt;
    valueFmt.setForeground(AppearanceManager::propValueForeground(m_view->palette()));
    for (const Row &row : rows) {
        cur.setCharFormat(nameFmt);
        cur.insertText(row.prop + QStringLiteral(":"));
        cur.setCharFormat(valueFmt);
        cur.insertText(QStringLiteral("\t"));
        cur.insertText(row.value);
        cur.insertBlock();
    }

    // 光标归位到文档开头，避免打开时选区残留
    m_view->setTextCursor(QTextCursor(m_view->document()));

    resize(520, qMin(int(rows.size()) * 22 + 40, 600));
}

PlaylistPropertiesDialog::PlaylistPropertiesDialog(QWidget *parent,
                                                   const PlaylistProvider::Container &container,
                                                   const QString &fallbackPath)
    : QDialog(parent) {
    buildShell();
    renderContainerDocument(container, fallbackPath);
}
