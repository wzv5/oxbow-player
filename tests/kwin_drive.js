// N193 外部施压模板：由 wintrace_drive.py 填占位符后交给 KWin 脚本通道执行。
// 一次装载只做一件事，回执行以 TAG 开头——同一次会话里反复装载同一脚本模块名会撞，
// 故调用方每次都换 __TAG__，只认带回自己 TAG 的行。
//   GEO    查询矩形        -> TAG "G" pid x y w h active mode
//   CURSOR 查询指针        -> TAG "C" x y
//   PRESS  合成器改矩形    -> TAG "P" pid w h   （同拍读回是旧值，别当结果用）
//   MIN    改最小化        -> TAG "M" pid bool
//   MAX    改最大化        -> TAG "V" pid vert horz
var TAG = "__TAG__";
var PID = __PID__;
var MODE = "__MODE__";

function findWindow(pid) {
    var list = workspace.windowList ? workspace.windowList() : workspace.clientList();
    for (var i = 0; i < list.length; i++) {
        if (list[i].pid === pid)
            return list[i];
    }
    return null;
}

var w = findWindow(PID);
if (!w) {
    print(TAG + " MISS");
} else if (MODE === "GEO") {
    var g = w.frameGeometry;
    print(TAG + " G " + PID + " " + g.x + " " + g.y + " " + g.width + " " + g.height
          + " " + (w.active ? 1 : 0) + " " + (w.maximizeMode ? 1 : 0));
} else if (MODE === "PRESS") {
    w.frameGeometry = { x: __X__, y: __Y__, width: __W__, height: __H__ };
    print(TAG + " P " + PID + " " + __W__ + "x" + __H__);
} else if (MODE === "MIN") {
    w.minimized = __BOOL__;
    print(TAG + " M " + PID + " __BOOL__");
} else if (MODE === "MAX") {
    w.setMaximize(__V__, __H2__);
    print(TAG + " V " + PID + " __V__ __H2__");
} else if (MODE === "CURSOR") {
    var c = workspace.cursorPos;
    print(TAG + " C " + c.x + " " + c.y);
} else {
    print(TAG + " ? unknown mode " + MODE);
}
