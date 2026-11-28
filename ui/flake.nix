{
  description = "drand: pure-QML Basecamp view over the drand_core module";

  inputs = {
    # Same builder as the core (Basecamp 0.3.x).
    logos-module-builder.url = "github:logos-co/logos-module-builder/0.3.1";
    # A GitHub ref, not path:../core (a relative path lock breaks a clean clone). The view only needs
    # the core's interface (LIDL), so this pins a commit that defines it.
    drand_core.url = "github:vpavlin/drand-relay/75211e43c09f4f9f54df12e40e5496494c1a82de?dir=core";
    drand_core.inputs.logos-module-builder.follows = "logos-module-builder";
  };

  outputs = inputs@{ logos-module-builder, ... }:
    logos-module-builder.lib.mkLogosQmlModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = inputs;
    };
}
