{
  description = "ECPS - Every Communication Program Sucks";

  inputs = {
    # every input is a commit, not a branch or tag: resolving those costs a GitHub API call
    # per run, and without a lock file (--no-write-lock-file) that hits the 60/hour limit
    # nixos-unstable as of 2026-11-03
    nixpkgs.url = "github:NixOS/nixpkgs/0bb2eedc20e4739f29e8045034f2828ad7054f8f";

    # fan engine and the header-only repos its install.sh would clone
    fan = { url = "github:6413/fan/5ec54c52f2d9cf24b5e6af0737febc484bd256e7"; flake = false; };
    WITCH = { url = "github:7244/WITCH/eb616f5e132a5d75c053a5d69d69f48e90dda42a"; flake = false; };
    BCOL = { url = "github:7244/BCOL/48de3320c1de4e34f908b5546330e73e33953fbf"; flake = false; };
    BLL = { url = "github:7244/BLL/06ae42a7d8ec242a0fe5dd28d07bde3c4e52dd3a"; flake = false; };
    BVEC = { url = "github:7244/BVEC/79138022d089d7fb7ea16d9fb510c3b057a68f99"; flake = false; };
    BDBT = { url = "github:7244/BDBT/80db1c524c4dc2bac3577f82d94514062b45ed46"; flake = false; };
    bcontainer = { url = "github:7244/bcontainer/3cff64db520724769e1397bbd6a333747eaa10a2"; flake = false; };
    pixfconv = { url = "github:7244/pixfconv/be836d06621b294f1d3cbb50d3b86665ff9fcb5b"; flake = false; };
    PIXF = { url = "github:6413/PIXF/af94c9963077e617b86ee4677fe9601a398915c2"; flake = false; };
    VulkanMemoryAllocator = { url = "github:GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/3aa921224c154a0d2c43912bc88e1c42ce1f7607"; flake = false; };
    # vulkan-sdk-1.4.335.0
    VulkanUtilityLibraries = { url = "github:KhronosGroup/Vulkan-Utility-Libraries/c010c19e796035e92fb3b0462cb887518a41a7c1"; flake = false; };
    # must match the utility headers above (fan's xmake.lua pins the same SDK), vulkan-sdk-1.4.335.0
    VulkanHeaders = { url = "github:KhronosGroup/Vulkan-Headers/2fa203425eb4af9dfc6b03f97ef72b0b5bcb8350"; flake = false; };

    # WebRTC for the server, the stream to browsers: libdatachannel v0.25.0 and what its submodules pin
    libdatachannel = { url = "github:paullouisageneau/libdatachannel/af4d275e6a61ba3da7ed83dec8d2edb63f51a2bc"; flake = false; };
    libjuice = { url = "github:paullouisageneau/libjuice/9924b454794e00237192c799b7d07d9c7b00af2e"; flake = false; };
    usrsctp = { url = "github:sctplab/usrsctp/6a768c4618ca2442cfda21064075f84ff94c1863"; flake = false; };
    plog = { url = "github:SergiusTheBest/plog/94899e0b926ac1b0f4750bfbd495167b4a6ae9ef"; flake = false; };

    # versions fan's xmake.lua pins: lunasvg v2.4.1, box2d v3.1.1
    lunasvg = { url = "github:sammycage/lunasvg/4166d0cccfc059b39d5ecfc372524375e59448f9"; flake = false; };
    box2d = { url = "github:erincatto/box2d/8c661469c9507d3ad6fbd2fea3f1aa71669c2fe3"; flake = false; };
  };

  outputs = { self, nixpkgs, ... }@inputs:
    let
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
      ecps = pkgs.callPackage ./nix/package.nix {
        llvmPackages = pkgs.llvmPackages_latest;
        gccForLibs = pkgs.gcc15.cc;
        ecpsSrc = self;
        fanSrc = inputs.fan;
        # the commits this build is made from, the in-app "check for updates" compares them with GitHub
        # a local build with uncommitted changes has no rev, only "<commit>-dirty": the commit is still
        # what the update check should compare, the changes are only in that one build
        ecpsRev = self.rev or (pkgs.lib.removeSuffix "-dirty" (self.dirtyRev or "unknown"));
        fanRev = inputs.fan.rev or "unknown";
        # 0 for a build with uncommitted changes: that one starts itself, never an update made in the app
        # (asked from dirtyRev: without a lock file Nix leaves rev out of a clean one too)
        ecpsTime = if self ? dirtyRev then 0 else self.lastModified or 0;
        fanTime = inputs.fan.lastModified or 0;
        lunasvgSrc = inputs.lunasvg;
        box2dSrc = inputs.box2d;
        vulkanHeadersSrc = inputs.VulkanHeaders;
        thirdParty = {
          inherit (inputs) WITCH BCOL BLL BVEC BDBT bcontainer pixfconv PIXF
            VulkanMemoryAllocator VulkanUtilityLibraries;
        };
      };
      # the server also runs on ARM (Oracle's free Ampere machines), the client is x86_64 only
      arm = "aarch64-linux";
      server-for = pkgs: pkgs.callPackage ./nix/server.nix {
        llvmPackages = pkgs.llvmPackages_latest;
        gccForLibs = pkgs.gcc15.cc;
        ecpsSrc = self;
        fanSrc = inputs.fan;
        thirdParty = { inherit (inputs) WITCH BCOL BLL BVEC BDBT bcontainer; };
        rtc = { inherit (inputs) libdatachannel libjuice usrsctp plog; };
      };
      ecps-server = server-for pkgs;
      ecps-server-arm = server-for nixpkgs.legacyPackages.${arm};
    in {
      packages.${system} = {
        inherit ecps ecps-server;
        default = ecps;
      };
      packages.${arm} = {
        ecps-server = ecps-server-arm;
        default = ecps-server-arm;
      };

      apps.${system} = {
        default = {
          type = "app";
          program = "${ecps}/bin/ecps";
        };
        server = {
          type = "app";
          program = "${ecps-server}/bin/ecps-server";
        };
      };
      apps.${arm}.server = {
        type = "app";
        program = "${ecps-server-arm}/bin/ecps-server";
      };

      overlays.default = final: prev: { inherit (self.packages.${system}) ecps ecps-server; };
    };
}
