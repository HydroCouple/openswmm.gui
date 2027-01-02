/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;

/// Open in Composer: the composition's name, its arrangement, and whether it starts from the
/// current model. It only asks; the caller writes the composition and starts Composer.
class ComposerOpenDialog final : public QDialog {
    Q_OBJECT
public:
    ComposerOpenDialog(const QString &suggestedName, const QString &mode, int installedFolders,
                       QWidget *parent = nullptr);
    QString name() const;
    QString mode() const;
    bool fromModel() const;
    void accept() override;

private:
    QLineEdit *name_ = nullptr;
    QComboBox *mode_ = nullptr;
    QCheckBox *fromModel_ = nullptr;
    QLabel *message_ = nullptr;
};
