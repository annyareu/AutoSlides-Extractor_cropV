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
    {uint8_t ok[]={0,0,0,2,0x65,0x99,0,0,0,1,0x06};check(ASEDecode::validLengthPrefixedNals(ok,sizeof(ok),4),"valid AVC framing");ok[0]=0x7f;check(!ASEDecode::validLengthPrefixedNals(ok,sizeof(ok),4),"oversized NAL even without KEY flag");}
    {uint8_t bad[]={0,0,0,0};check(!ASEDecode::validLengthPrefixedNals(bad,sizeof(bad),4),"empty NAL");check(!ASEDecode::validLengthPrefixedNals(bad,3,4),"truncated prefix");}
    {ASEDecode::Coverage c(0);c.expect(4);c.observe(4);c.fault(6,"malformed non-key packet");c.expect(7);c.observe(7);c.finish(12,true);check(c.issues().size()==1&&c.issues()[0].start==6&&c.issues()[0].end==7&&c.issues()[0].recovered,"recover after missing key flag");}
    {
        auto norm=ASEDecode::normalizeExpectedTimestamps({-500,66666,33333,0,33333,100000,105000},100000);
        check(norm.size()==3&&norm[0]==0&&norm[1]==33333&&norm[2]==66666,"normalize filters pre-roll/tail and deduplicates");
    }
    {
        ASEDecode::TimestampMatcher m(ASEDecode::normalizeExpectedTimestamps({0,33333,66666,99999},100000));
        std::vector<int64_t> skipped;
        check(m.observe(0,&skipped)&&m.observe(33400,&skipped)&&m.observe(66600,&skipped)&&m.observe(99950,&skipped),"matches within tolerance");
        m.finish(&skipped);
        check(m.matchedCount()==4&&skipped.empty(),"all frames matched without skips");
    }
    {
        ASEDecode::TimestampMatcher m(ASEDecode::normalizeExpectedTimestamps({0,33333,66666,99999},120000));
        std::vector<int64_t> skipped;
        check(m.observe(0,&skipped),"first frame matched");
        check(m.observe(66666,&skipped),"resyncs after single skipped frame");
        m.finish(&skipped);
        check(m.matchedCount()==2&&skipped.size()==2&&skipped[0]==33333&&skipped[1]==99999,"records skipped middle and tail timestamps");
    }
    std::cout<<"decode coverage, timestamp matcher and packet framing: 12 tests passed\n";
}
