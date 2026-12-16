#include "smartcopyplan.h"
#include <iostream>
using namespace SmartPlan;
#define CHECK(x) do { if(!(x)) {std::cerr<<"Failure line "<<__LINE__<<": "<<#x<<"\n";return 1;} } while(false)
int main(){
    std::vector<Packet> p;
    for(Time t:{Time(0),Time(10),Time(20)}) {
        p.push_back({t,t-2,2,true});
        p.push_back({t+6,t,3,false});
        p.push_back({t+3,t+3,1,false});
        p.push_back({t+8,t+4,4,false});
    }
    auto r=build(p,30,{{11,12}},{{0,0},{22,1}},0);
    CHECK(r.copied==(std::vector<Range>{{10,20}}));
    int n=0;Time prev=-100;
    for(auto e:r.entries){
        CHECK(e.dts>prev && e.dts<=e.pts);prev=e.dts;
        if(e.copy){CHECK(e.pts>=10&&e.pts<20);++n;}
    }
    CHECK(n==4);
    CHECK(r.entries.front().pts==0 && r.entries.back().pts==28);
    auto all=build(p,30,{{0,30}},{{0,0}},0);
    CHECK(all.entries.size()==p.size());
    for(size_t i=0;i<p.size();++i)CHECK(all.entries[i].copy&&all.entries[i].pts==p[i].pts&&all.entries[i].dts==p[i].dts);
    auto none=build(p,30,{},{{0,0}},0);
    CHECK(none.entries.size()==2 && none.copied.empty());
    auto lead=build(p,30,{},{{12,0}},0);
    CHECK(lead.copied==(std::vector<Range>{{0,20}}));
    // Auto Capture must not extend video into a neighbouring presentation.
    // Preserve the selected edge frames and the source DTS of the middle GOP.
    const auto screen=build(p,30,{{6,26}},{{0,0},{6,1},{8,2},{20,3},{23,4},{26,5}},0,true);
    CHECK(screen.copied==(std::vector<Range>{{10,20}}));
    size_t packet=4;
    std::vector<Time> sparse;
    for(auto e:screen.entries){
        if(e.copy){
            CHECK(packet<8 && e.pts==p[packet].pts && e.dts==p[packet].dts);
            ++packet;
        }else sparse.push_back(e.pts);
    }
    CHECK(packet==8);
    CHECK(sparse==(std::vector<Time>{0,6,8,20,23,26,28}));
    CHECK(build(p,30,{{11,12}},{{0,0}},0,true).copied.empty());
    CHECK(build(p,30,{{0,10},{20,30}},{{0,0},{10,1}},0,true).copied==
          (std::vector<Range>{{0,10},{20,30}}));
    bool bad=false;auto broken=p;broken[2].pts=10;try{build(broken,30,{},{{0,0}},0);}catch(const std::invalid_argument&){bad=true;}CHECK(bad);
    std::cout<<"SmartCopy plan: B-frame, variable timestamps, lead-in, all-copy, still-only and invalid GOP tests passed\n";
}
