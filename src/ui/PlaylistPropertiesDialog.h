#pragma once

#include "pch.h"

#include "entities/PlaylistEntity.h"
#include "providers/PlaylistProvider.h"

// N120：属性对话框独立部件。实体 / 容器两条构造路径共用同一套外壳与行渲染；实体路径
// 自带异步元数据求值与写回（关闭即取消，结果静默丢弃）。上行只允许 metadataCommitted
// 数据信号，不持有宿主指针、不 include 宿主头
class PlaylistPropertiesDialog : public QDialog {
    Q_OBJECT
  public:
    // 实体路径：缓存已有值先装填；需要求值的一类先按 pending 态渲染，续作写回后重渲染
    PlaylistPropertiesDialog(QWidget *parent, const PlaylistEntity::Ptr &entity);
    // 容器路径：数据枚举时已齐，同步即时，无 pending、无异步、无信号
    PlaylistPropertiesDialog(QWidget *parent, const PlaylistProvider::Container &container,
                             const QString &fallbackPath);
    // PropResult 定义在 .cpp（含 MediaInfoHelper::Data），析构随之定义在 .cpp
    ~PlaylistPropertiesDialog() override;

  signals:
    // 实体路径写回实体缓存后、重渲染前发射；提前关闭、结果被静默丢弃时不发射
    void metadataCommitted();

  private:
    struct PropResult; // 求值结果载体：FileMeta + MediaInfoHelper::Data

    // 共用外壳：只读文本框 + 边距布局
    void buildShell();
    // 实体路径渲染器：按给定结果构建整篇内容（pending 时只放已有值 + 占位）
    void renderDocument(const PropResult *r, bool pending);
    // 容器路径渲染器：视觉语言与实体路径一致，数据逻辑独立
    void renderContainerDocument(const PlaylistProvider::Container &container,
                                 const QString &fallbackPath);
    // 实体路径异步续作：已处理旗挡重复投递，closed 旗挡提前关闭；写回后发
    // metadataCommitted 再重渲染
    void onEvalFinished();

    QTextEdit *m_view = nullptr;
    PlaylistEntity::Ptr m_entity;               // 实体本体由共享计数副本保活（跨嵌套事件循环）
    std::shared_ptr<PropResult> m_result;       // 求值结果（构造期装缓存值，任务体写回）
    std::shared_ptr<std::atomic_bool> m_closed; // 关闭旗：finished 置位（事件，非轮询）
    bool m_needFileMeta = false;
    bool m_needMediaMeta = false;
    bool m_handled = false; // 已处理旗：双路径投递只结算一次
};