// AppPaths 单例只初始化一次（N202），本套件消费测试进程的首次 initializePaths

#include "pch.h"

#include <QtTest/QtTest>

#include "AppPaths.h"

class TestAppPaths : public QObject {
    Q_OBJECT

  private slots:
    void hostIniDirAdopted();
};

void TestAppPaths::hostIniDirAdopted() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(QDir(tmp.path()).mkdir(QStringLiteral("cfg")));
    // 带尾分隔符传入，钉住去尾行为
    const QString dirWithSlash = tmp.path() + QStringLiteral("/cfg/");
    App::initializePaths(dirWithSlash);

    const QString expectedDir = tmp.path() + QStringLiteral("/cfg");
    QCOMPARE(App::paths().iniDir(), expectedDir);
    QCOMPARE(App::paths().iniFile(), expectedDir + QStringLiteral("/oxbow.ini"));
    QVERIFY(QFileInfo::exists(expectedDir));
    QVERIFY(!QFileInfo::exists(expectedDir + QStringLiteral("/oxbow.ini")));
}

QTEST_MAIN(TestAppPaths)
#include "tst_AppPaths.moc"
