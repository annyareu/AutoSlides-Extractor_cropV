#include "motionplan.h"
#include <iostream>
using namespace MotionPlan;
#define CHECK(x) do { if(!(x)) {std::cerr<<"Failure at "<<__LINE__<<": "<<#x<<'\n';return 1;} } while(false)
int main() {
    CHECK(normalize({{2,4},{0,2},{7,8},{3,6}},10)==(std::vector<Range>{{0,6},{7,8}}));
    CHECK(normalize({},10).empty());
    CHECK(expandToBoundaries({{3,5},{8,9}}, {0,2,4,6,8,10})==(std::vector<Range>{{2,6},{8,10}}));
    CHECK(expandToBoundaries({{2,4},{4,5}}, {0,2,4,6})==(std::vector<Range>{{2,6}}));
    CHECK(expandToBoundaries({}, {0,5}).empty());
    StableRuns simple(100,20);for(Time t=0;t<100;t+=5) simple.observe(t,t==50);CHECK(simple.finish().empty());
    StableRuns shortRun(100,20);for(Time t=0;t<100;t+=5)shortRun.observe(t,t==30 || t==35);CHECK(shortRun.finish()==(std::vector<Range>{{30,35}}));
    StableRuns motion(100,20,3);for(Time t=0;t<100;t+=5)motion.observe(t,t>=30&&t<=60);CHECK(motion.finish()==(std::vector<Range>{{27,63}}));
    StableRuns all(100,20);for(Time t=0;t<100;t+=5)all.observe(t,true);CHECK(all.finish()==(std::vector<Range>{{0,100}}));
    StableRuns one(100,20);one.observe(0,false);CHECK(one.finish()==(std::vector<Range>{{0,100}}));
    StableRuns delayed(100,20);for(Time t=10;t<100;t+=5)delayed.observe(t,false);CHECK(delayed.finish()==(std::vector<Range>{{0,10}}));
    StableRuns tail(100,20);for(Time t=0;t<100;t+=5)tail.observe(t,t==90);CHECK(tail.finish()==(std::vector<Range>{{90,100}}));
    bool invalid=false;try{normalize({{-1,2}},5);}catch(const std::invalid_argument&){invalid=true;}CHECK(invalid);
    invalid=false;try{expandToBoundaries({{1,2}},{0,4,3,6});}catch(const std::invalid_argument&){invalid=true;}CHECK(invalid);
    invalid=false;try{StableRuns s(10,2);s.observe(0,false);s.observe(0,false);}catch(const std::invalid_argument&){invalid=true;}CHECK(invalid);
    invalid=false;try{StableRuns s(10,2);s.finish();}catch(const std::runtime_error&){invalid=true;}CHECK(invalid);
    StableRuns longRun(14400000000LL,2000000);for(Time n=0;n<432000;++n)longRun.observe(n*1000000/30,false);CHECK(longRun.finish().empty());
    std::cout<<"17 motion-plan assertions passed (including 432000-frame run)\n";
}
