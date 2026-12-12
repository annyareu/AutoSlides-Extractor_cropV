#include "autocontent.h"
#include <iostream>
#include <stdexcept>
#include <vector>
int main(){
    const int w=64,h=48;std::vector<unsigned char> a(w*h*3,100),b=a;
    auto diff=[&]{return ASEContent::differs(a.data(),w*3,b.data(),w*3,w,h);};
    auto check=[](bool v){if(!v)throw std::runtime_error("content regression");};
    check(!diff());for(auto& x:b)x+=3;check(!diff());b=a;b[3*(w*21+31)]=200;check(diff());
    b=a;for(int i=0;i<3;++i)b[3*(w*21+31+i)]=145;check(diff());
    b=a;for(int y=20;y<28;++y)for(int x=32;x<40;++x)b[3*(w*y+x)]=115;check(diff());
    b=a;check(!diff());check(ASEContent::differs(nullptr,0,b.data(),w*3,w,h));
    std::cout<<"auto content: 7 tests passed\n";
}
