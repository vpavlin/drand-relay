# Tests

Both are plain C++ programs (blst + OpenSSL), built outside the module:

```sh
B=$(nix build --no-link --print-out-paths nixpkgs#blst)
O=$(nix build --no-link --print-out-paths nixpkgs#openssl.dev)
OL=$(nix build --no-link --print-out-paths nixpkgs#openssl.out)
g++ -std=c++17 verify_test.cpp -I$B/include -I$O/include $B/lib/libblst.a -L$OL/lib -lcrypto -Wl,-rpath,$OL/lib -o verify_test && ./verify_test
g++ -std=c++17 -Wno-deprecated-declarations tlock_test.cpp -I$B/include -I$O/include $B/lib/libblst.a -L$OL/lib -lcrypto -Wl,-rpath,$OL/lib -o tlock_test
```

`tlock_test` needs the tlock-rs reference tool in `tlvec/` (`cargo build --release` there), a file
it sealed to a past round, and that round's signature:

```sh
(cd tlvec && cargo build --release)    # tlock-rs pinned to 717a5d1
R=34349536
S=$(curl -s https://api.drand.sh/52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971/public/$R | jq -r .signature)
tlvec/target/release/tlvec enc $R "hello from tlock-rs" > rs.age
./tlock_test rs.age $S $R tlvec/target/release/tlvec
```
