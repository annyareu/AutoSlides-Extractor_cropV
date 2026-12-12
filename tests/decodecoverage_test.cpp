#include "decodecoverage.h"
#include <iostream>
#include <stdexcept>
void check(bool v,const char* why){if(!v)throw std::runtime_error(why);}
int main(){
    {ASEDecode::Coverage c(0);for(int t=0;t<12;t+=2){c.expect(t);check(c.observe(t),"clean frame");}c.finish(12,true);check(c.issues().empty()&&!c.incomplete(),"clean decode");}
    {ASEDecode::Coverage c(0);for(int t=0;t<12;t+=2){c.expect(t);if(t!=6)check(c.observe(t),"valid recovered frame");}c.finish(12,true);check(c.issues().size()==1,"one silent omission");auto i=c.issues()[0];check(i.start==6&&i.end==8&&i.recovered&&!c.incomplete(),"recovered IDR interval");}
    {ASEDecode::Coverage c(0);c.expect(0);c.expect(2);c.observe(0);c.observe(2);c.expect(4);c.losePending("decoder invalid data");c.expect(6);c.observe(6);c.finish(8,true);check(c.issues().size()==1&&c.issues()[0].start==4&&c.issues()[0].end==6&&c.issues()[0].recovered,"explicit decoder recovery");}
    {ASEDecode::Coverage c(0);c.expect(0);c.observe(0);c.expect(10);c.finish(12,true);check(c.incomplete()&&c.issues()[0].start==10&&c.issues()[0].end==12,"missing tail");}
    {ASEDecode::Coverage c(5);c.expect(5);c.observe(5);c.expect(7);c.observe(7);c.finish(15,false);check(c.incomplete()&&c.issues()[0].start==7&&c.issues()[0].end==15,"fatal demux preserves clock");}
    {ASEDecode::Coverage c(0);c.expect(0);c.expect(2);c.observe(0);c.observe(2);c.finish(4,true);check(c.issues().empty(),"buffered output");}
    std::cout<<"decode coverage: 6 tests passed\n";
}
