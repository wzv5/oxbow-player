#include "pch.h"

#include <QtTest/QtTest>

#include "shim/ShimOptions.h"

// N139：宿主命令行策略的契约测试——选项串形态、非选项与空名、pre-init 名单、
// 宿主接管的渲染面两项与列表操作后缀

namespace {

using S = std::string;
using Pairs = std::vector<std::pair<S, S>>;

QString q(const S &value) { return QString::fromStdString(value); }

S valueOf(const Pairs &options, const S &name, bool *found = nullptr) {
    for (const auto &[item, value] : options) {
        if (item != name)
            continue;
        if (found)
            *found = true;
        return value;
    }
    if (found)
        *found = false;
    return {};
}

} // namespace

class TestShimOptions : public QObject {
    Q_OBJECT

  private slots:
    void parseOptionForms();
    void parseDropsUnusableArgs();
    void preInitOnlyMatchesWholeNames();
    void hostOwnsRenderSurfaceOptions();
    void listOpsSplitIntoBaseAndMode();
};

void TestShimOptions::parseOptionForms() {
    const Pairs options = Shim::parseOptions({"--msg-level=all=v", "--terminal"});
    QCOMPARE(int(options.size()), 2);
    QCOMPARE(q(valueOf(options, "msg-level")), QStringLiteral("all=v"));
    QCOMPARE(q(valueOf(options, "terminal")), QStringLiteral("yes"));

    QCOMPARE(q(valueOf(Shim::parseOptions({"--af=lavfi=a=b"}), "af")), QStringLiteral("lavfi=a=b"));
    bool found = false;
    QCOMPARE(q(valueOf(Shim::parseOptions({"--vo="}), "vo", &found)), QString());
    QCOMPARE(found, true);
    // --no-x 不接受值，给了也不采信
    QCOMPARE(q(valueOf(Shim::parseOptions({"--no-idle=yes"}), "idle")), QStringLiteral("no"));
    QCOMPARE(q(valueOf(Shim::parseOptions({"--title= A "}), "title")), QStringLiteral(" A "));
}

void TestShimOptions::parseDropsUnusableArgs() {
    QCOMPARE(int(Shim::parseOptions({"movie.mkv", "https://a/b", "-v"}).size()), 0);
    QCOMPARE(int(Shim::parseOptions({"--", "--=1", "--no-"}).size()), 0);
    // "no" 本身是合法名字，不因两字符前缀被剥掉
    const Pairs options = Shim::parseOptions({"--no"});
    QCOMPARE(int(options.size()), 1);
    QCOMPARE(q(valueOf(options, "no")), QStringLiteral("yes"));
}

void TestShimOptions::preInitOnlyMatchesWholeNames() {
    QCOMPARE(Shim::isPreInitOnly("config"), true);
    QCOMPARE(Shim::isPreInitOnly("config-dir"), true);
    QCOMPARE(Shim::isPreInitOnly("player-operation-mode"), true);
    QCOMPARE(Shim::isPreInitOnly("idle"), true);
    QCOMPARE(Shim::isPreInitOnly("volume"), false);
    QCOMPARE(Shim::isPreInitOnly("configuration"), false);
    QCOMPARE(Shim::isPreInitOnly("scripts-dir"), false);
    QCOMPARE(Shim::isPreInitOnly(""), false);
}

void TestShimOptions::hostOwnsRenderSurfaceOptions() {
    QCOMPARE(Shim::hostOwnsOption("wid"), true);
    QCOMPARE(Shim::hostOwnsOption("force-window"), true);
    // vo 不在接管之列：可用驱动集合不确定，过滤误杀比放行更坏
    QCOMPARE(Shim::hostOwnsOption("vo"), false);
    QCOMPARE(Shim::hostOwnsOption("wo"), false);
    QCOMPARE(Shim::hostOwnsOption("config"), false);
}

void TestShimOptions::listOpsSplitIntoBaseAndMode() {
    struct Row {
        const char *name;
        const char *base;
        const char *mode;
    };
    const Row rows[] = {
        {"af-add", "af", "add"},       {"sub-file-set", "sub-file", "set"},
        {"vf-append", "vf", "append"}, {"playlist-pre", "playlist", "pre"},
        {"af-clr", "af", "clr"},       {"af-remove", "af", "remove"},
        {"af-toggle", "af", "toggle"},
    };
    S base;
    S mode;
    for (const Row &row : rows) {
        QVERIFY(Shim::isListOp(row.name));
        QVERIFY(Shim::splitListOp(row.name, base, mode));
        QCOMPARE(q(base), QString::fromUtf8(row.base));
        QCOMPARE(q(mode), QString::fromUtf8(row.mode));
    }
    QCOMPARE(Shim::isListOp("-add"), false);
    QCOMPARE(Shim::isListOp("add"), false);
    QCOMPARE(Shim::isListOp("volume"), false);
    base = S("keep");
    mode = S("keep");
    QCOMPARE(Shim::splitListOp("volume", base, mode), false);
    QCOMPARE(q(base), QStringLiteral("keep"));
    QCOMPARE(q(mode), QStringLiteral("keep"));
}

QTEST_GUILESS_MAIN(TestShimOptions)
#include "tst_ShimOptions.moc"
