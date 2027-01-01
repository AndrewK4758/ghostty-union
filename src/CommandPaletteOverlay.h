#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QFrame;
class QLineEdit;
class QListWidget;

struct CommandPaletteItem {
    QString id;
    QString category;
    QString title;
    QString subtitle;
    QString shortcutHint;
    QStringList keywords;
    std::function<void()> callback;
};

/// Pure scoring helper for Command Palette fuzzy filtering.
/// Returns >= 0 on match (higher = better), or -1 on no match.
[[nodiscard]] int scoreCommandPaletteMatch(const QString &query, const CommandPaletteItem &item);

class CommandPaletteOverlay final : public QWidget {
    Q_OBJECT

public:
    explicit CommandPaletteOverlay(QWidget *parent = nullptr);

    void present(const QList<CommandPaletteItem> &items);
    void dismiss();
    void setFilterText(const QString &text);
    [[nodiscard]] int visibleItemCount() const;

Q_SIGNALS:
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void rebuildFilteredList(const QString &query);
    void activateSelectedRow();
    void positionCard();

    QFrame *m_card = nullptr;
    QLineEdit *m_input = nullptr;
    QListWidget *m_list = nullptr;
    QList<CommandPaletteItem> m_allItems;
    QList<int> m_filteredIndices;
};
