{
  lib,
  llvmPackages,
  gccForLibs,
  overrideCC,
  stdenv,
  stdenvNoCC,
  fetchurl,
  _7zz,
  cmake,
  xmake,
  pkg-config,
  mold,
  makeWrapper,
  copyDesktopItems,
  makeDesktopItem,
  libuv,
  glfw,
  libpng,
  libwebp,
  freetype,
  fmt,
  shaderc,
  zlib,
  ffmpeg-full,
  vulkan-headers,
  vulkan-loader,
  gtk3,
  gsettings-desktop-schemas,
  openssl,
  curl,
  xorg,
  # the X libraries under their new names; an older nixpkgs without them falls back to the xorg set
  libx11 ? xorg.libX11,
  libxcb ? xorg.libxcb,
  libxrandr ? xorg.libXrandr,
  libxinerama ? xorg.libXinerama,
  libxcursor ? xorg.libXcursor,
  libxi ? xorg.libXi,
  libxtst ? xorg.libXtst,
  libxkbcommon,
  wayland,
  pipewire,
  dbus,
  libopus,
  libpulseaudio,
  alsa-lib,
  # capture through xdg-desktop-portal + PipeWire instead of the X11 root window
  withWaylandCapture ? true,
  # sources, pinned by the flake
  ecpsSrc,
  fanSrc,
  thirdParty,
  lunasvgSrc,
  box2dSrc,
  vulkanHeadersSrc,
  # git commits of ecpsSrc and fanSrc, written to build-info for the update check
  ecpsRev ? "unknown",
  fanRev ? "unknown",
  # when those commits were made, in seconds: nix/start.sh sees from them which build is newer. 0: not known
  ecpsTime ? 0,
  fanTime ? 0,
}:

let
  # fan uses `import std`, which needs clang >= 20 and libstdc++ >= 15
  clangStdenv = overrideCC llvmPackages.stdenv (llvmPackages.clang.override { inherit gccForLibs; });

  # fan's imgui freetype backend targets the lunasvg 2.x API
  lunasvg = stdenv.mkDerivation {
    pname = "lunasvg";
    version = "2.4.1";
    src = lunasvgSrc;
    nativeBuildInputs = [ cmake ];
    cmakeFlags = [ "-DBUILD_SHARED_LIBS=ON" ];
  };

  box2d = stdenv.mkDerivation {
    pname = "box2d";
    version = "3.1.1";
    src = box2dSrc;
    nativeBuildInputs = [ cmake ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=ON"
      "-DBOX2D_SAMPLES=OFF"
      "-DBOX2D_BENCHMARKS=OFF"
      "-DBOX2D_DOCS=OFF"
      "-DBOX2D_UNIT_TESTS=OFF"
    ];
  };

  # nixpkgs' headers can be newer than the pinned Vulkan-Utility-Libraries, whose
  # vk_enum_string_helper.h then names enums the headers no longer have
  vulkanHeaders = vulkan-headers.overrideAttrs {
    version = "1.4.335.0";
    src = vulkanHeadersSrc;
  };

  # the piano recordings, kept out of the source archive (.gitattributes export-ignore): fetched once with
  # a fixed hash and kept in the store, so an update doesn't download them again. Keep the v1.0.5 release
  # (or move this to a newer one) as long as this points at it
  piano = stdenvNoCC.mkDerivation {
    pname = "ecps-piano";
    version = "1";
    src = fetchurl {
      url = "https://github.com/6413/ecps_gui/releases/download/v1.0.5/ecps_piano.7z";
      hash = "sha256-Pr8wA3JUO7UZkCQAbNOFs5MGuyDnETUezDeBQ0R2k0E=";
    };
    nativeBuildInputs = [ _7zz ];
    unpackPhase = "7zz x $src";
    installPhase = ''cp -r "audio/steinway keys" $out'';
  };

  assetDirs = [ "shaders" "fonts" "icons" "images" "audio" "effects" ];
in
clangStdenv.mkDerivation {
  pname = "ecps";
  version = "0-unstable";

  src = ecpsSrc;

  # shaderc: only its glslc, for fan/shaders/compile.sh
  nativeBuildInputs = [ xmake pkg-config mold makeWrapper copyDesktopItems (lib.getBin shaderc) ];

  # _FORTIFY_SOURCE makes glibc's clang path wrap fprintf & co. in static inline
  # overloads, which libstdc++'s std module can't export
  hardeningDisable = [ "fortify" "fortify3" ];

  buildInputs = [
    libuv glfw libpng libwebp freetype fmt zlib ffmpeg-full
    vulkanHeaders vulkan-loader gtk3 openssl curl
    libx11 libxcb libxrandr libxinerama libxcursor libxi
    libxkbcommon wayland lunasvg box2d libopus
  ] ++ lib.optionals withWaylandCapture [ pipewire dbus ];

  # fan's xmake.lua and the ecps sources sit next to each other, like the dev layout
  unpackPhase = ''
    runHook preUnpack
    cp -r --no-preserve=mode ${fanSrc} fan
    cp -r --no-preserve=mode $src ecps_gui
    runHook postUnpack
  '';
  sourceRoot = ".";

  patchPhase = ''
    runHook prePatch

    # same layout install.sh produces with git clone
    inc=fan/third_party/fan/include
    mkdir -p $inc/vulkan $inc/VulkanMemoryAllocator/include
    ${lib.concatMapStrings (name: ''
      if [ -d ${thirdParty.${name}}/${name} ]; then
        mkdir -p $inc/${name} && cp -r ${thirdParty.${name}}/${name}/. $inc/${name}/
      else
        cp -r ${thirdParty.${name}} $inc/${name}
      fi
    '') [ "WITCH" "BCOL" "BLL" "BVEC" "BDBT" "bcontainer" "pixfconv" "PIXF" ]}
    cp ${thirdParty.VulkanMemoryAllocator}/include/vk_mem_alloc.h $inc/
    cp ${thirdParty.VulkanMemoryAllocator}/include/vk_mem_alloc.h $inc/VulkanMemoryAllocator/include/
    cp ${thirdParty.VulkanUtilityLibraries}/include/vulkan/*.h $inc/vulkan/
    chmod -R u+w fan
    runHook postPatch
  '';

  buildPhase = ''
    runHook preBuild
    export HOME=$TMPDIR XMAKE_ROOT=y

    # xmake runs clang-scan-deps directly, bypassing the cc-wrapper, so hand it the
    # include paths and resource dir the wrapper would normally add
    mkdir -p $TMPDIR/bin
    ln -s ${llvmPackages.clang-unwrapped}/bin/clang-scan-deps $TMPDIR/bin/
    export PATH=$TMPDIR/bin:$PATH

    # xmake finds `import std` through libstdc++.modules.json, whose relative
    # source paths break because nix splits gcc's headers and libs into separate
    # outputs. Write one with absolute paths; -B makes -print-file-name find it.
    std_cc=$(echo ${gccForLibs}/include/c++/*/bits/std.cc)
    [ -f "$std_cc" ] || { echo "libstdc++ std module source not found in ${gccForLibs}" >&2; exit 1; }
    mkdir -p $TMPDIR/stdmod
    cat > $TMPDIR/stdmod/libstdc++.modules.json <<EOF
    {"version": 1, "revision": 1, "modules": [
      {"logical-name": "std", "source-path": "$std_cc", "is-std-library": true},
      {"logical-name": "std.compat", "source-path": "$(dirname $std_cc)/std.compat.cc", "is-std-library": true}
    ]}
    EOF
    # clang adds include/c++/<ver>/backward for libstdc++ on its own, but the
    # wrapper's header list leaves it out; std.cc needs <strstream> from there
    export NIX_CFLAGS_COMPILE="$NIX_CFLAGS_COMPILE -B$TMPDIR/stdmod -isystem$(dirname $(dirname $std_cc))/backward"
    clang++ -print-file-name=libstdc++.modules.json

    # same order the wrapper uses: C++ stdlib headers, compiler flags, then libc
    # (glibc's headers like features.h come from libc-cflags via -idirafter)
    wrapper_flags=""
    for f in libcxx-cxxflags cc-cxxflags cc-cflags libc-cflags; do
      if [ -f $NIX_CC/nix-support/$f ]; then
        wrapper_flags="$wrapper_flags $(cat $NIX_CC/nix-support/$f)"
      fi
    done
    export ECPS_EXTRA_CFLAGS="$NIX_CFLAGS_COMPILE $wrapper_flags -resource-dir=$(clang++ -print-resource-dir)"

    export ECPS_WAYLAND_CAPTURE=${if withWaylandCapture then "1" else "0"}
    bash ecps_gui/nix/build-ecps.sh fan ecps_gui clang
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    share=$out/share/ecps
    mkdir -p $out/bin $out/libexec $share
    cp $(find fan/build -type f -name a.exe -path '*release*' | head -n1) $out/libexec/ecps
    for d in ${toString assetDirs}; do
      [ -d fan/$d ] && cp -r fan/$d $share/
    done
    cp ecps_gui/client/webrtc.html $share/
    # the piano the host plays a viewer's MIDI keyboard with, found through ECPS_PIANO_DIR below
    ln -s ${piano} $share/steinway-keys
    # which commits this build is from, the in-app update check compares them with the latest on GitHub
    printf 'ecps=%s\nfan=%s\necps_time=%s\nfan_time=%s\n' "${ecpsRev}" "${fanRev}" \
      "${toString ecpsTime}" "${toString fanTime}" > $share/build-info
    install -Dm644 fan/icons/ecps_logo.png $out/share/icons/hicolor/256x256/apps/ecps.png

    # runs it from the user's own folder, or the update made in the app when that is newer
    sed -e "s|@shell@|${stdenv.shell}|" -e "s|@out@|$out|g" ecps_gui/nix/start.sh > $out/bin/ecps
    chmod +x $out/bin/ecps
    # the file picker (send file) is a GTK file chooser, which aborts without its gsettings schemas
    wrapProgram $out/bin/ecps \
      --set-default ECPS_PIANO_DIR $share/steinway-keys \
      --set ECPS_BUILD_INFO $share/build-info \
      --prefix PATH : ${lib.makeBinPath [ curl ]} \
      --prefix LD_LIBRARY_PATH : ${lib.makeLibraryPath [ vulkan-loader libpulseaudio alsa-lib libx11 libxtst ]} \
      --prefix XDG_DATA_DIRS : ${gtk3}/share/gsettings-schemas/${gtk3.name}:${gsettings-desktop-schemas}/share/gsettings-schemas/${gsettings-desktop-schemas.name}
    runHook postInstall
  '';

  desktopItems = [
    (makeDesktopItem {
      name = "ecps";
      desktopName = "ECPS";
      comment = "Every Communication Program Sucks - screen sharing client";
      exec = "ecps";
      icon = "ecps";
      categories = [ "Network" "VideoConference" ];
    })
  ];

  meta = {
    description = "ECPS screen sharing / communication client built on the fan engine";
    homepage = "https://github.com/6413/ecps_gui";
    license = lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
    mainProgram = "ecps";
  };
}
