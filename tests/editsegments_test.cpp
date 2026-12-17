#include "editsegments.h"
#include <iostream>
#include <stdexcept>
#include <string>

int main() {
    using namespace EditSegments;
    // Keep side effects and checks active in Release builds as well.
    int count = 0;
    auto check = [&](bool ok) {
        ++count;
        if (!ok) throw std::runtime_error("Edit segments check " + std::to_string(count));
    };
    std::vector<Time> marks;
    std::vector<Range> cuts;
    check(add(marks,20,100) && add(marks,40,100));
    check(!add(marks,40,100) && !add(marks,0,100) && cuts.empty());
    check((fragment(points(marks,cuts,100),40,true)==Range{20,40}));
    cuts=set(cuts,{20,40},true,100);
    check((cuts==std::vector<Range>{{20,40}}));
    add(marks,30,100);
    auto part=fragment(points(marks,cuts,100),35);
    check((part==Range{30,40}));
    cuts=set(cuts,part,false,100);
    check((cuts==std::vector<Range>{{20,30}}));
    cuts=set(cuts,{60,90},true,100);
    check((cuts==std::vector<Range>{{20,30},{60,90}}));
    cuts=set(cuts,{10,95},false,100);
    check(cuts.empty() && marks.size()==3);
    check((fragment(points({}, {},100),100)==Range{0,100}));
    // A previous "keep only" project becomes cuts without changing any
    // output time. After loading, S and D operate in the same orientation.
    cuts=complement({{10,30},{60,90}},100);
    check((cuts==std::vector<Range>{{0,10},{30,60},{90,100}}));
    cuts=set(cuts,{30,40},false,100);
    cuts=set(cuts,{70,80},true,100);
    check((complement(cuts,100)==std::vector<Range>{{10,40},{60,70},{80,90}}));
    check(complement({{0,100}},100).empty());
    check((complement({},100)==std::vector<Range>{{0,100}}));
    std::cout << count << " checks passed\n";
}
