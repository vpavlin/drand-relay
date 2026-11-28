# Tests

Both are plain C++ programs (blst + OpenSSL), built outside the module.

The module compiles blst from source with `-D__BLST_PORTABLE__` (see `core/CMakeLists.txt`):
nixpkgs' `blst` is built with `-D__ADX__` when the build machine has ADX, and then dies with
SIGILL on x86_64 CPUs without BMI2/ADX (Sandy Bridge, Ivy Bridge, Haswell). To check a build on
such a CPU without one, run the test under `qemu-x86_64 -cpu SandyBridge` (from `nixpkgs#qemu-user`;
link against the system libc and libcrypto so qemu can load it):

```sh
S=<blst source, e.g. the flake's blst-src input>
gcc -O2 -fno-builtin -fPIC -D__BLST_PORTABLE__ -c $S/src/server.c -o server.o
gcc -O2 -fPIC -D__BLST_PORTABLE__ -c $S/build/assembly.S -o assembly.o
ar rcs libblst.a server.o assembly.o
g++ -std=c++17 verify_test.cpp -I$S/bindings libblst.a -lcrypto -o verify_test
qemu-x86_64 -cpu SandyBridge ./verify_test     # PASS; with -D__ADX__ instead: SIGILL
```

The commands below use nixpkgs' blst, which is fine on the machine that runs them:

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
