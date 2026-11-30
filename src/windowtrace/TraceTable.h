#pragma once

#include "pch.h"

// N193：轨迹表的格式单点。表头、字段编排与转义只在这里出现一次，
// 记录器与判据脚本（tests/wintrace.py）认的是同一份列序。
namespace TraceTable {

inline const char *header() {
    return "row,epoch_ms,t_ms,beat,scenario,round,step,action,arg,want,raw_geo,source,cover,"
           "qt_state,geo,frame_geo,normal_geo,screen_geo,dpr,spontaneous,minimized,"
           "nat_zoomed,nat_showcmd,nat_rcnormal,nat_netwm,nat_frame_extent,video,detail";
}

// 自由文本字段：逗号、引号、换行一律换成占位符——detail 里用手写的 k=v;k=v，
// 出现逗号说明调用方写错了，宁可看得见地坏掉，也不让列数漂移
inline QString field(const QString &value) {
    QString out = value;
    out.replace(QLatin1Char(','), QLatin1Char('/'));
    out.replace(QLatin1Char('"'), QLatin1Char('\''));
    out.replace(QLatin1Char('\n'), QLatin1Char(' '));
    out.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return out;
}

// 逻辑像素矩形：WxH+X+Y；空矩形写空字段而不是 0x0+0+0，
inline QString rect(const QRect &r) {
    if (r.isNull() || !r.isValid())
        return QString();
    return QStringLiteral("%1x%2+%3+%4").arg(r.width()).arg(r.height()).arg(r.x()).arg(r.y());
}

inline QString rectOrDash(const QRect &r) { return rect(r); }

inline QString number(double value, int precision) {
    return QString::number(value, 'f', precision);
}

} // namespace TraceTable
