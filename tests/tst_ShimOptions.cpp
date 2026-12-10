#include "pch.h"

#include <QtTest/QtTest>

#include "shim/ShimOptions.h"

// 宿主命令行策略的契约测试（N139、N211）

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

QStringList filesOf(const Shim::LaunchArgs &args) {
    QStringList out;
    for (const S &f : args.files)
        out << q(f);
    return out;
}

} // namespace

class TestShimOptions : public QObject {
    Q_OBJECT

  private slots:
    void parseOptionForms();
    void parseDropsUnusableArgs();
    void splitArgsSeparatesFilesAndOptions();
    void splitArgsTerminatorRules();
    void preInitOnlyMatchesWholeNames();
    void hostOwnsRenderSurfaceOptions();
    void hostOwnsRegisterSwitches();
    void assocActionRecognition();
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

void TestShimOptions::splitArgsSeparatesFilesAndOptions() {
    const Shim::LaunchArgs args = Shim::splitArgs({"a.mkv", "--fullscreen", "b.mkv", "-"});
    QCOMPARE(int(args.options.size()), 1);
    QCOMPARE(q(valueOf(args.options, "fullscreen")), QStringLiteral("yes"));
    QCOMPARE(filesOf(args),
             (QStringList{QStringLiteral("a.mkv"), QStringLiteral("b.mkv"), QStringLiteral("-")}));
    // 空串参数进文件表，不在分流层丢弃
    QCOMPARE(filesOf(Shim::splitArgs({"", "a.mkv"})),
             (QStringList{QString(), QStringLiteral("a.mkv")}));
    QCOMPARE(q(valueOf(Shim::splitArgs({"--title=x"}).options, "title")), QStringLiteral("x"));
}

void TestShimOptions::splitArgsTerminatorRules() {
    const Shim::LaunchArgs args = Shim::splitArgs({"--fullscreen", "--", "--x", "-x", "a.mkv"});
    QCOMPARE(int(args.options.size()), 1);
    QCOMPARE(q(valueOf(args.options, "fullscreen")), QStringLiteral("yes"));
    QCOMPARE(filesOf(args),
             (QStringList{QStringLiteral("--x"), QStringLiteral("-x"), QStringLiteral("a.mkv")}));
    const Shim::LaunchArgs bare = Shim::splitArgs({"--"});
    QCOMPARE(int(bare.options.size()), 0);
    QCOMPARE(int(bare.files.size()), 0);
    QCOMPARE(filesOf(Shim::splitArgs({"a.mkv", "--", "b.mkv"})),
             (QStringList{QStringLiteral("a.mkv"), QStringLiteral("b.mkv")}));
    // 第二个 -- 起是普通文件名，且它不再影响选项表
    const Shim::LaunchArgs twice = Shim::splitArgs({"--", "--"});
    QCOMPARE(filesOf(twice), (QStringList{QStringLiteral("--")}));
    QCOMPARE(int(twice.options.size()), 0);
    // 值里带 -- 的不受影响
    const Shim::LaunchArgs log = Shim::splitArgs({"--log-file=--", "a.mkv"});
    QCOMPARE(q(valueOf(log.options, "log-file")), QStringLiteral("--"));
    QCOMPARE(filesOf(log), (QStringList{QStringLiteral("a.mkv")}));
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

void TestShimOptions::hostOwnsRegisterSwitches() {
    QCOMPARE(Shim::hostOwnsOption("register"), true);
    QCOMPARE(Shim::hostOwnsOption("unregister"), true);
    QCOMPARE(Shim::hostOwnsOption("registering"), false);
    QCOMPARE(Shim::hostOwnsOption("unregistered"), false);
}

void TestShimOptions::assocActionRecognition() {
    using A = Shim::AssocAction;
    // 裸开关与 =yes 经 parseOptions 归一为同形
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--register"}))), int(A::Register));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--register=yes"}))), int(A::Register));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--unregister"}))), int(A::Unregister));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--unregister=yes"}))), int(A::Unregister));
    // 值为 no 只是未设置，不构成动作
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--no-register"}))), int(A::None));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--register=no"}))), int(A::None));
    // 两动作并存：选项表中先出现的生效
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--register", "--unregister"}))),
             int(A::Register));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--unregister", "--register"}))),
             int(A::Unregister));
    // no 形态不拦住扫描
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--register=no", "--unregister"}))),
             int(A::Unregister));
    // -- 之后全是文件
    const Shim::LaunchArgs terminated = Shim::splitArgs({"--", "--register"});
    QCOMPARE(int(Shim::assocAction(terminated)), int(A::None));
    QCOMPARE(filesOf(terminated), (QStringList{QStringLiteral("--register")}));
    // 选项可后置；值内带 -- 的无关
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"a.mkv", "--register"}))), int(A::Register));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({"--log-file=--", "--register"}))),
             int(A::Register));
    QCOMPARE(int(Shim::assocAction(Shim::splitArgs({}))), int(A::None));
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
