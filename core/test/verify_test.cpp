// Golden vectors from api.drand.sh (quicknet). Build: see core/test/README or run.sh.
#include "../src/drand_verify.hpp"
#include <openssl/sha.h>
#include <cstdio>
static std::array<uint8_t,32> sha(const uint8_t*p,size_t n){std::array<uint8_t,32>o;SHA256(p,n,o.data());return o;}
int main(){
  int fails=0;
  struct V{uint64_t r;const char*sig;const char*rnd;} v[]={
    {34349536,"85c9c5c119af17263722c75f8394c10650cbb660e5f6cdd9cd1ea7a4a235912fefdfc0352d74cad5b542de8511a65021","33268e64c8479f2666705804e159438f50582ccc8329269e7ff2e80724c2aed7"},
  };
  for(auto&x:v){auto r=drand::verifyRound(x.r,x.sig,sha);
    bool ok=r.valid&&r.randomness==x.rnd; printf("round %llu valid=%d rnd_ok=%d %s\n",(unsigned long long)x.r,r.valid,r.randomness==x.rnd,r.error.c_str()); if(!ok)fails++;
    auto bad=drand::verifyRound(x.r+1,x.sig,sha); printf("  wrong round rejected=%d (%s)\n",!bad.valid,bad.error.c_str()); if(bad.valid)fails++;}
  auto g=drand::verifyRound(1,"zz",sha); if(g.valid)fails++;
  printf("roundAt(timeOf(34349536))=%lld\n",(long long)drand::roundAt(drand::timeOf(34349536)));
  if(drand::roundAt(drand::timeOf(34349536))!=34349536)fails++;
  printf(fails?"FAIL\n":"PASS\n"); return fails?1:0;}
