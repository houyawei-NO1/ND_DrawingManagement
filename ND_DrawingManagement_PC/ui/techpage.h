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
class QTextBrowser;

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
    void showConfirmDetail();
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

    void showItemDetail();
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
    void movePlanUp();
    void movePlanDown();

    void reloadLanding();
    void showLandingPartChildren();
    void showLandingReviewDetail();
    void showLandingDocDetail();
    void showLandingChangeDetail();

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
    void setProjectTitle(const QString &html);

    QWidget *buildConfirmPage();
    QWidget *buildNoticePage();
    QWidget *buildProjectPage();
    QWidget *buildLandingPage();

    bool m_loggedIn = false;
    int m_selectedProjectId = -1;
    QJsonArray m_projectRows;
    QSet<QString> m_collapsedGroups;

    QTabWidget *m_tabs = nullptr;
    QWidget *m_confirmPage = nullptr;
    QWidget *m_noticePage = nullptr;
    QWidget *m_projectPage = nullptr;
    QWidget *m_landingPage = nullptr;

    // 项目落地 / 量产导入：与研发过程的「项目管理」完全独立
    QJsonArray m_landingProjects;
    int m_landingProjectId = -1;
    QListWidget *m_landingProjectList = nullptr;
    QLineEdit *m_edtLandingSearch = nullptr;
    QTextBrowser *m_landingStatus = nullptr;
    QTableWidget *m_landingDocTable = nullptr;
    QTextBrowser *m_landingDocDetail = nullptr;
    QTableWidget *m_landingPartTable = nullptr;
    QTextBrowser *m_landingPartDetail = nullptr;
    QLineEdit *m_edtLandingPartSearch = nullptr;
    QTableWidget *m_landingRevTable = nullptr;
    QLineEdit *m_edtLandingRevSearch = nullptr;
    QTableWidget *m_landingMoldTable = nullptr;
    QTableWidget *m_landingReviewTable = nullptr;
    QTableWidget *m_landingSnapshotTable = nullptr;
    QTableWidget *m_landingFindingTable = nullptr;   // 电子评审单：本版物料的「问题 + 改进要求」
    QTextBrowser *m_landingReviewDetail = nullptr;
    QTableWidget *m_landingChangeTable = nullptr;
    QTextBrowser *m_landingChangeDetail = nullptr;
    QTableWidget *m_landingSummaryTable = nullptr;

    QTableWidget *m_confirmTable = nullptr;
    QTextBrowser *m_confirmDetail = nullptr;
    QTextBrowser *m_confirmReplyDetail = nullptr;
    QTableWidget *m_noticeTable = nullptr;

    QListWidget *m_projectList = nullptr;
    QLineEdit *m_edtProjectSearch = nullptr; // 项目列表快速定位
    QLabel *m_projectInfo = nullptr;
    QList<QLabel *> m_projectTitleLabels;    // 三个三级页签各自的项目标题
    QTableWidget *m_itemTable = nullptr;
    QTextBrowser *m_itemDetail = nullptr;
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
