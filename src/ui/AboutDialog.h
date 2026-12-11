#pragma once

#include "pch.h"

// N102：关于对话框——独立 QDialog
class AboutDialog : public QDialog {
    Q_OBJECT
  public:
    explicit AboutDialog(QWidget *parent = nullptr);
};
