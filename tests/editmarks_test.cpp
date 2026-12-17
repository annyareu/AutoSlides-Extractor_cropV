#include "editmarks.h"
#include <iostream>

int main()
{
    using namespace EditMarks;
    constexpr Time sec = 1000000, duration = 7200 * sec;
    int count = 0;
    auto check = [&](bool ok) {
        ++count;
        if (!ok) throw std::runtime_error("Edit marks check " + std::to_string(count));
    };
    const char* srt =
        "\xef\xbb\xbf" "1\r\n00:00:00,000 --> 00:00:02,000\r\nText\r\nMore text\r\n\r\n"
        "2\r\n00:00:02,000 --> 00:00:03,700\r\nS03:30-11:50\r\n\r\n"
        "3\r\n00:01:00,000 --> 00:01:02,005\r\nAnother caption";
    auto r = parse(srt, duration);
    check(r.keep && r.usesChoice && r.marks == Ranges{{0,3700000}, {60000000,62005000}});
    auto cut = parse(srt, duration, false);
    check(!cut.keep && cut.usesChoice && cut.marks == r.marks);
    check(cut.kept == Ranges{{3700000,60000000}, {62005000,duration}});
    check(parse("смотреть с 03:30 по 11:50", duration).marks == Ranges{{210*sec,710*sec}});
    check(parse("03:30 – 11:50", duration, false).marks == Ranges{{210*sec,710*sec}});
    check(parse("S00:00-17:22\nS23:00-55:21", duration, false).kept == Ranges{{0,1042*sec},{1380*sec,3321*sec}});
    check(parse("D00:00-17:22\rD23:00-55:21", duration).kept == Ranges{{1042*sec,1380*sec},{3321*sec,duration}});
    check(parse("S00:00:00-17:22:222\nS23:00:00-55:21:444", duration).marks ==
          Ranges{{0,1042222000},{1380*sec,3321444000}});
    check(readTime("17:22:222") == 1042222000);
    check(readTime("01:02:03.123456") == 3723123456);
    check(readTime("01:02:03:400") == 3723400000);
    check(readTime("66:50,25") == 4010250000);
    auto mixed = parse("S00:00-00:10\nS00:16-00:22\nd 00:05-00:19\nD00:20-00:21", duration);
    check(mixed.keep && !mixed.usesChoice && mixed.marks == Ranges{{0,5*sec},{19*sec,20*sec},{21*sec,22*sec}});
    auto edl = parse("1.123456  2.003  0\n4\t8\t0", duration);
    check(!edl.keep && !edl.usesChoice && edl.marks == Ranges{{1123456,2003000},{4*sec,8*sec}});
    for (auto parsed : {r, cut, mixed, edl}) {
        for (auto edlMode : {true,false}) {
            auto out = format(parsed.marks, parsed.keep, duration, edlMode);
            auto back = parse(out, duration);
            check(back.error == Error::None && back.kept == parsed.kept);
        }
    }
    check(parse("1 2 1", duration).error == Error::Action);
    check(parse("1 2 3", duration).error == Error::Action);
    check(parse("D00:00-02:00:00",duration).error == Error::NothingLeft);
    check(parse("S00:00-00:02\nD00:00-00:02",duration).error == Error::NothingLeft);
    check(parse("S01:10-01:10",duration).error == Error::Bounds);
    check(parse("S00:10-00:09",duration).error == Error::Bounds);
    check(parse("S00:10-12:00:01",duration).error == Error::Bounds);
    check(parse("S00:10-00:61",duration).error == Error::Syntax);
    check(parse("S00:10-00:11.1234567",duration).error == Error::Syntax);
    check(parse("S00:00-00:01\ninvalid",duration).line == 2);
    check(parse("S00:00-00:01\ninvalid",duration).marks.empty());
    check(parse("1\n00:00:00,000 --> invalid\nCaption",duration).error == Error::Syntax);
    check(parse(" \n",duration).error == Error::Empty);
    check(parse("S9999999999999999999999:00-00:00",duration).error == Error::Syntax);
    check(parse("S00:01-00:03\nS00:02-00:04",duration).marks == Ranges{{sec,4*sec}});
    auto suffixS=parse("00:00:03,012 --> 00:00:05,456789 S",duration,false);
    check(suffixS.keep && !suffixS.usesChoice && suffixS.kept==Ranges{{3012000,5456789}});
    auto suffixD=parse("00:00:03,012 --> 00:00:05,456789 d",duration,true);
    check(!suffixD.keep && !suffixD.usesChoice && suffixD.marks==suffixS.marks);
    check(suffixD.kept==Ranges{{0,3012000},{5456789,duration}});
    auto suffixMixed=parse("00:00:08,001 --> 00:00:09,001 D\n"
                           "00:00:03,000 --> 00:00:05,000 S",duration,false);
    check(!suffixMixed.keep && !suffixMixed.usesChoice &&
          suffixMixed.kept==Ranges{{0,8001000},{9001000,duration}});
    check(suffixMixed.markers==std::vector<Time>{3*sec,5*sec,8001000,9001000});
    auto touching=parse("00:00:01,000 --> 00:00:02,000 D\n00:00:02,000 --> 00:00:03,000 S",duration);
    check(touching.error==Error::None && touching.kept==Ranges{{0,sec},{2*sec,duration}});
    auto conflict=parse("00:00:01,000 --> 00:00:05,000 D\n00:00:02,000 --> 00:00:03,000 S",duration);
    check(conflict.error==Error::ConflictingMarks && conflict.kept.empty() && conflict.marks.empty() && conflict.markers.empty());
    check(parse("00:00:01,000 --> 00:00:02,000 S\n00:00:03,000 --> 00:00:04,000",duration).error==Error::ConflictingMarks);
    check(parse("00:00:01,000 --> 00:00:02,000 DS",duration).error==Error::Syntax);
    check(parse("00:00:01,000 --> 00:00:02,000 X1:10 X2:40 Y1:10 Y2:30\ncaption",duration).kept==Ranges{{sec,2*sec}});
    check(srtTimeText(0)=="00:00:00,000");
    check(srtTimeText(3012000)=="00:00:03,012");
    check(srtTimeText(5456789)=="00:00:05,456789");
    check(srtTimeText(3723123456)=="01:02:03,123456");
    check(format(suffixS.marks,true,duration)=="00:00:03,012 --> 00:00:05,456789 S\n");
    auto neutral=std::vector<Time>{sec,2*sec,4*sec,6*sec};
    auto fullMarks=format({{2*sec,6*sec}},false,10*sec,false,neutral);
    auto reopened=parse(fullMarks,10*sec);
    check(reopened.kept==Ranges{{0,2*sec},{6*sec,10*sec}} && reopened.markers==neutral);
    check(parse(format({},false,10*sec),10*sec).kept==Ranges{{0,10*sec}});
    auto allKept=parse(format({},false,10*sec,false,neutral),10*sec);
    check(allKept.kept==Ranges{{0,10*sec}} && allKept.markers==neutral);
    std::cout << count << " checks passed\n";
}
