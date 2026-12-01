{
  description = "drand_core: drand quicknet randomness on Logos Delivery (Basecamp core module)";

  inputs = {
    # Basecamp 0.3.x: builder 0.3.1 (release tag).
    logos-module-builder.url = "github:logos-co/logos-module-builder/0.3.1";
    delivery_module.url = "github:logos-co/logos-delivery-module/v0.4.0";
    # rln_module 0.20 (required by delivery_module 0.4.0): the v0.4 testnet runs RLN; installing drand_core brings the RLN stack. Same rev as delivery.
    rln_module.follows = "delivery_module/rln_module";
    # blst source, compiled in CMakeLists.txt with __BLST_PORTABLE__. nixpkgs' blst is built
    # with -D__ADX__ when the build machine has ADX, and then crashes (SIGILL) on CPUs
    # without BMI2/ADX (before Broadwell). Portable picks the fast path at run time.
    blst-src = { url = "github:supranational/blst/v0.3.14"; flake = false; };
  };

  outputs = inputs@{ logos-module-builder, blst-src, ... }:
    logos-module-builder.lib.mkLogosModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = builtins.removeAttrs inputs [ "blst-src" ];
      preConfigure = "export BLST_SRC=${blst-src}";
    };
}
