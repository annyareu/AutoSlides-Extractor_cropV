#pragma once
#include "motionplan.h"
#include <QString>

namespace Editor {
using MotionPlan::Range;
using MotionPlan::Time;
inline constexpr Time second = 1000000;

inline QString stamp(Time time)
{
    const auto ms = time / 1000;
    return QString("%1:%2:%3.%4").arg(qlonglong(ms / 3600000), 2, 10, QChar('0'))
        .arg(qlonglong(ms / 60000 % 60), 2, 10, QChar('0'))
        .arg(qlonglong(ms / 1000 % 60), 2, 10, QChar('0'))
        .arg(qlonglong(ms % 1000), 3, 10, QChar('0'));
}

inline QString rangeLabel(Range range)
{
    return stamp(range.start) + " – " + stamp(range.end);
}

}
