#pragma once

#include "pch.h"

#include "ExternalTool.h"

// N142：外部工具路径选择控件——可编辑下拉（首项为自动项）+ 浏览按钮。
// 取值按文本语义（不依赖 currentIndex 是否被编辑动作重置），候选与自定义输入
// 共用同一条规则。
class ExternalToolPathCombo : public QWidget {
    Q_OBJECT
  public:
    // iniDir 是候选的第一个位置；插件目录在构造期从 App::paths() 定格——两者一起喂给
    // ExternalTool 的两只函数，本类不读单点之外的东西
    ExternalToolPathCombo(const ExternalToolSpec &spec, const QString &iniDir,
                          QWidget *parent = nullptr);

    // 逻辑值：自动 = 空串；编辑框文本去空白后为空、或等于自动项文案均视为自动，
    // 其余返回文本本身
    QString value() const;

    // 回填：空串选自动项并清空编辑框；非空按 data 精确匹配候选项，未命中以
    // 自定义文本显示。不触发 changed()（pending 更新由调用方负责）
    void setPath(const QString &path);

  signals:
    void changed();

  private:
    void browse();

    ExternalToolSpec m_spec;
    QString m_pluginDir;
    QString m_iniDir;
    QString m_autoLabel;
    QComboBox *m_combo = nullptr;
};
