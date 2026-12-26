// Runs scenarios of CRTC_0.cpp without the rest of the machine, for compare.py. One scenario per line on stdin :
// R0..R15, number of characters, number of writes, then (character, register, value) per write.
#include <cstdio>
#include <vector>
#include <string>
#include <map>
#include <list>
#include <set>
#include <functional>
#include <memory>
#include <thread>
#include <mutex>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <iostream>
#include <atomic>
#include <deque>
#include <queue>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <windows.h>
#define private public
#define protected public
#include <cstdio>
#include "CRTC.h"
#include "Sig.h"
// scenario : R0..R15, n, count, then (char, reg, val)* ; many scenarios on stdin
int main(){ int r[16]; while(scanf("%d",&r[0])==1){ for(int i=1;i<16;i++)scanf("%d",&r[i]); int n,k; scanf("%d %d",&n,&k);
 static int ev[4096][3]; for(int i=0;i<k;i++)scanf("%d %d %d",&ev[i][0],&ev[i][1],&ev[i][2]);
 static char sm[sizeof(CSig)+64]; memset(sm,0,sizeof sm); CSig*sig=(CSig*)sm; CRTC c; c.SetSig(sig); c.DefinirTypeCRTC(CRTC::HD6845S); c.Reset();
 auto w=[&](int a,int v){c.WriteBus(0xBC00,(unsigned char)a,0);c.WriteBus(0xBD00,(unsigned char)v,0);};
 for(int i=0;i<16;i++)w(i,r[i]); int e=0;
 for(int i=0;i<n;i++){ c.ClockCharacter(); while(e<k&&ev[e][0]==i){w(ev[e][1],ev[e][2]);e++;}
  printf("%d %d %d %d %d %d %d %d %d\n",c.hcc_,c.vcc_,c.AddressC9(),c.ma_&0x3FFF,(int)c.DispEn(0),(int)c.DispEn(1),(int)c.hsync_,(int)c.VSyncPin(),c.vlc_);}
 printf("#\n");} }
