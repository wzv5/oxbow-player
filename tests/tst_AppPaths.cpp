// AppPaths 单例只初始化一次（N202），本套件消费测试进程的首次 initializePaths

#include "pch.h"

#include <QtTest/QtTest>

#include "AppPaths.h"

class TestAppPaths : public QObject {
    Q_OBJECT

  private slots:
    void hostIniDirAdopted();
    void pluginLayout();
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

// 表驱动喂模块路径，每行先造出目录形态；macOS 无插件形态，形状成立的行也断言 false
void TestAppPaths::pluginLayout() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString root = tmp.path();

#ifdef Q_OS_WIN
    const QString entry = QStringLiteral("main.dll");
    const QString core = QStringLiteral("oxbowcore.dll");
    const QString other = QStringLiteral("main.so");
#else
    const QString entry = QStringLiteral("main.so");
    const QString core = QStringLiteral("oxbowcore.so");
    const QString other = QStringLiteral("main.dll");
#endif
#ifdef Q_OS_MACOS
    const bool shapeHolds = false;
#else
    const bool shapeHolds = true;
#endif

    const QString singleFile = QStringLiteral("oxbow.dll");
    const QString wrongLeaf = QStringLiteral("main.dll");
    const QString flatModule = QStringLiteral("oxbowcore.so");

    // dir 下放 files，module 是喂判据的那一枚（同目录内）
    struct Row {
        QString dir;
        QStringList files;
        QString module;
        bool expected;
    };
    const Row rows[] = {
        {QStringLiteral("t1/scripts/oxbow"), {entry}, entry, shapeHolds},
        {QStringLiteral("t2/scripts/oxbow"), {core, entry}, core, shapeHolds},
        {QStringLiteral("t3/scripts/oxbow"), {core}, core, false},
        {QStringLiteral("t4/scripts/oxbow"), {core, other}, core, false},
        {QStringLiteral("t5/scripts"), {singleFile}, singleFile, false},
        {QStringLiteral("t6/x"), {wrongLeaf}, wrongLeaf, false},
        {QStringLiteral("t7/mpv"), {flatModule}, flatModule, false},
    };

    for (const Row &row : rows) {
        QVERIFY(QDir(root).mkpath(row.dir));
        const QDir abs(root + QLatin1Char('/') + row.dir);
        // 判据只看存在性，空文件即可
        for (const QString &name : row.files) {
            QFile f(abs.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        }
        QCOMPARE(App::isPluginLayout(abs.filePath(row.module)), row.expected);
    }
    QCOMPARE(App::isPluginLayout(QString()), false);
}

QTEST_MAIN(TestAppPaths)
#include "tst_AppPaths.moc"
