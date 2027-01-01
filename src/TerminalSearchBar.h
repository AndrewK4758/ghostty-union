#pragma once

#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

class TerminalSearchBar final : public QWidget {
    Q_OBJECT

public:
    explicit TerminalSearchBar(QWidget *parent = nullptr);

    void focusInputAndSelectAll();
    void setQueryText(const QString &text, bool emitSignal = false);
    [[nodiscard]] QString queryText() const;
    [[nodiscard]] bool isCaseSensitive() const;
    [[nodiscard]] bool isRegex() const;
    void setMatchStatus(int selectedIndexZeroBased, int totalMatches, bool invalidRegex = false);
    void setOptions(bool caseSensitive, bool regex, bool emitSignal = false);

Q_SIGNALS:
    void queryChanged(const QString &query, bool caseSensitive, bool regex);
    void findOlderRequested();
    void findNewerRequested();
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void emitQueryChanged();

    QLineEdit *m_input = nullptr;
    QLabel *m_countLabel = nullptr;
    QPushButton *m_caseBtn = nullptr;
    QPushButton *m_regexBtn = nullptr;
    QPushButton *m_olderBtn = nullptr;
    QPushButton *m_newerBtn = nullptr;
    QPushButton *m_closeBtn = nullptr;
};
