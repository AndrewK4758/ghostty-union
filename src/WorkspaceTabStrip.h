#pragma once

#include <QList>
#include <QString>
#include <QTabBar>

class QPaintEvent;

class WorkspaceTabStrip final : public QTabBar {
    Q_OBJECT

public:
    struct TabItemView {
        QString persistedTitle;
        QString liveTitleHint;
        int paneCount = 1;
        bool isStartupActive = false;
    };

    explicit WorkspaceTabStrip(QWidget *parent = nullptr);

    void setTabs(const QList<TabItemView> &items, int currentIndex);
    void setStartupActiveIndex(int index);
    [[nodiscard]] QString displayTitleAt(int index) const;
    [[nodiscard]] int paneCountAt(int index) const;
    [[nodiscard]] bool isStartupActiveAt(int index) const;

Q_SIGNALS:
    void tabSelected(int index);
    void tabReorderRequested(int fromIndex, int toIndex);

protected:
    [[nodiscard]] QSize tabSizeHint(int index) const override;
    [[nodiscard]] QSize minimumTabSizeHint(int index) const override;
    void paintEvent(QPaintEvent *event) override;

private:
    static QString resolveDisplayTitle(const TabItemView &item, int index);
    static QString resolveTooltipText(const TabItemView &item, int index);
    void syncTabMetadata(int index);

    QList<TabItemView> m_items;
};
