{
  description = "drand: pure-QML Basecamp view over the drand_core module";

  inputs = {
    # Same builder as the core (Basecamp 0.3.x).
    logos-module-builder.url = "github:logos-co/logos-module-builder/0.3.1";
    # A GitHub ref, not path:../core (a relative path lock breaks a clean clone). The view only needs
    # the core's interface (LIDL), so this pins a commit that defines it.
    drand_core.url = "github:vpavlin/drand-relay/9c5d87b74c189cf50968d3dac81ba4a6f66952a9?dir=core";
    drand_core.inputs.logos-module-builder.follows = "logos-module-builder";
  };

  outputs = inputs@{ logos-module-builder, ... }:
    logos-module-builder.lib.mkLogosQmlModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = inputs;
    };
}
