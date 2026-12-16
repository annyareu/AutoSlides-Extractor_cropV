#include "hybridcapture.h"
#include "captureplan.h"
#include <iostream>
int main(){
    using namespace ASEScreen;
    using MotionPlan::Time;
    const Time s=1000000,d=30*s;
    const std::vector<Time> quiet={0,5*s,15*s,25*s};
    if(!baselineBursts(quiet,d).empty())return 1;
    auto suspicious=baselineBursts({0,5*s,7*s,9*s,20*s},d);
    if(suspicious.size()!=1||!inside(suspicious,5*s)||inside(suspicious,15*s))return 2;
    BurstGate gate(d);
    gate.event(12*s);gate.event(12*s+400000);
    if(gate.active(12*s+400000))return 3;
    gate.event(13*s);
    if(!gate.active(13*s)||!inside(gate.ranges(),12*s)||inside(gate.ranges(),17*s))return 4;
    gate.event(14*s);gate.event(15*s);
    if(!gate.active(16*s))return 5;
    std::cout<<"Quiet slide list preserved; bursts request detail, including their onset.\n";
}
