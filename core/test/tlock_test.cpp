// Interop test against tlock-rs (tlock_age): tlvec enc/dec. Usage: tlock_test <rs.age> <sig> <round> <tlvec>
#include "../src/tlock.hpp"
#include "../src/drand_verify.hpp"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <cstdlib>
int main(int argc,char**argv){
  const char* PK=drand::kQuicknetPublicKey; const char* CH=drand::kQuicknetChain;
  std::ifstream f(argv[1]); std::stringstream ss; ss<<f.rdbuf();
  int fails=0;
  auto r=tlock::open(ss.str(), argv[2]);
  printf("open rs-sealed: ok=%d round=%llu text='%s' err=%s\n",r.ok,(unsigned long long)r.round,r.text.c_str(),r.error.c_str()); if(!r.ok)fails++;
  auto bad=tlock::open(ss.str(), "a46e52f23d7df37ebceff45ec2ddf262ac4e4036e67f4b81d71973a741fbbfc4d1ec406570d03210c28fd42ebe1f2b5f");
  printf("open with wrong sig rejected=%d (%s)\n",!bad.ok,bad.error.c_str()); if(bad.ok)fails++;
  std::string big(70000,'x'); big+="END";
  for(auto msg: {std::string("hello from drand_core"), std::string(""), big}){
    auto s=tlock::seal(msg, strtoull(argv[3],0,10), PK, CH);
    if(!s.ok){printf("seal failed %s\n",s.error.c_str());fails++;continue;}
    std::ofstream o("/tmp/claude-1000/cpp.age"); o<<s.text; o.close();
    auto back=tlock::open(s.text, argv[2]); printf("self round-trip len=%zu ok=%d same=%d\n",msg.size(),back.ok,back.text==msg); if(!back.ok||back.text!=msg)fails++;
    std::string cmd=std::string(argv[4])+" dec "+argv[2]+" < /tmp/claude-1000/cpp.age > /tmp/claude-1000/rsout.txt";
    int rc=system(cmd.c_str()); std::ifstream ro("/tmp/claude-1000/rsout.txt"); std::stringstream rs; rs<<ro.rdbuf();
    printf("  tlock-rs opens it: rc=%d same=%d\n",rc,rs.str()==msg); if(rc||rs.str()!=msg)fails++;
  }
  printf(fails?"FAIL\n":"PASS\n"); return fails?1:0; }
