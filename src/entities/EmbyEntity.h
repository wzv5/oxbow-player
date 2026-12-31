#pragma once

#include "pch.h"

#include "PlaylistEntity.h"

inline constexpr char kEmbyScheme[] = "emby://";

// Emby 叶子实体（N244）：元数据只来自枚举期注入，canCompute* 恒假
class EmbyEntity : public PlaylistEntity {
  public:
    EmbyEntity(QString path, const std::shared_ptr<ServiceRegistry> &registry)
        : PlaylistEntity(std::move(path), registry) {}

    Ptr clone() const override { return std::make_shared<EmbyEntity>(*this); }

    bool isLocalFile() const override { return false; }
    bool exists() const override { return true; } // 不可判定，不参与失效清理
    bool canComputeFileMeta() const override { return false; }
    bool canComputeMediaMeta() const override { return false; }

  protected:
    FileMeta computeFileMeta() const override { return {}; }   // 恒不被调
    MediaMeta computeMediaMeta() const override { return {}; } // 恒不被调

    // 通用文件图标；仅 GUI 线程
    QIcon computeIcon() const override {
        static QFileIconProvider provider;
        return provider.icon(QFileIconProvider::File);
    }
};
