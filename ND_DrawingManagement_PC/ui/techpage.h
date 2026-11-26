#ifndef TECHPAGE_H
#define TECHPAGE_H

#include <QWidget>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>

class QTabWidget;
class QTableWidget;
class QListWidget;
class QLabel;
class QPushButton;
class QLineEdit;

// 技术板块：项目管理 / 技术确认 / 技术通知
class TechPage : public QWidget
{
    Q_OBJECT
public:
    explicit TechPage(QWidget *parent = nullptr);

    void setLoggedIn(bool loggedIn);
    void onPageShown();

private slots:
    void reloadConfirm();
    void addConfirm();
    void editConfirm();
    void deleteConfirm();

    void reloadNotice();
    void addNotice();
    void editNotice();
    void deleteNotice();

    void reloadProjects();
    void onProjectSelected();
    void addProject();
    void editProject();
    void deleteProject();
    void reloadProjectData();

    void addProgress();
    void deleteProgress();
    void addItem();
    void editItem();
    void deleteItem();
    void addIssue();
    void editIssue();
    void deleteIssue();
    void addPlan();
    void editPlan();
    void deletePlan();
    void completePlan();
    void delayPlan();

private:
    QJsonArray query(const QString &kind, const QJsonObject &args = QJsonObject());
    bool write(const QString &kind, const QJsonObject &args);
    QJsonObject currentRow(QTableWidget *table, int row) const;
    int currentProjectId() const;
    void applyLoginState();
    void fillTable(QTableWidget *table, const QJsonArray &rows,
                   const QStringList &keys, const QStringList &headers);
    QString projectPriority(const QJsonObject &project);
    void renderProjects();
    void selectProject(int id);

    QWidget *buildConfirmPage();
    QWidget *buildNoticePage();
    QWidget *buildProjectPage();

    bool m_loggedIn = false;
    int m_selectedProjectId = -1;
    QJsonArray m_projectRows;
    QSet<QString> m_collapsedGroups;

    QTabWidget *m_tabs = nullptr;
    QWidget *m_confirmPage = nullptr;
    QWidget *m_noticePage = nullptr;
    QWidget *m_projectPage = nullptr;

    QTableWidget *m_confirmTable = nullptr;
    QTableWidget *m_noticeTable = nullptr;

    QListWidget *m_projectList = nullptr;
    QLabel *m_projectInfo = nullptr;
    QTableWidget *m_progressTable = nullptr;
    QTableWidget *m_itemTable = nullptr;
    QTableWidget *m_issueTable = nullptr;
    QTableWidget *m_planTable = nullptr;

    QPushButton *m_btnConfirmAdd = nullptr;
    QPushButton *m_btnConfirmEdit = nullptr;
    QPushButton *m_btnConfirmDelete = nullptr;
    QPushButton *m_btnNoticeAdd = nullptr;
    QPushButton *m_btnNoticeEdit = nullptr;
    QPushButton *m_btnNoticeDelete = nullptr;
    QPushButton *m_btnProjectAdd = nullptr;
    QPushButton *m_btnProjectEdit = nullptr;
    QPushButton *m_btnProjectDelete = nullptr;
    QList<QPushButton *> m_writeButtons;
};

#endif // TECHPAGE_H
