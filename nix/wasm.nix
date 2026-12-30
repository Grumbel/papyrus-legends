# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

# The WebAssembly build: the game compiled with Emscripten into a web page
# (index.html, papyrus-legends.js, papyrus-legends.wasm). SDL3 and zlib are
# built from source so nothing is downloaded during the build. The page asks
# for the game; it is not part of the package. Drawing is WebGL 2, which is
# OpenGL ES 3.0. Everything is built with threads.
#
#   nix build .#papyrus-legends-wasm   the site, in result/
#   nix run .#papyrus-legends-wasm     serve it locally and open a browser

{ pkgs
, version
, source
, nuked-opl3
, sdlSrc
, sdlVersion
, zlibSrc
}:

let
  emscripten = pkgs.emscripten;

  # Emscripten writes to its cache; start from the prebuilt one in the
  # store (libc, libc++ ...) instead of building those again.
  setupEmCache = name: ''
    export EM_CACHE="$TMPDIR/emcache-${name}"
    cp -r ${emscripten}/share/emscripten/cache "$EM_CACHE"
    chmod -R u+w "$EM_CACHE"
  '';

  # Static SDL3 and zlib for wasm32, installed in one prefix.
  sdl3Wasm = pkgs.stdenv.mkDerivation {
    pname = "sdl3-wasm";
    version = sdlVersion;
    dontUnpack = true;
    dontConfigure = true;
    dontUseCmakeConfigure = true;
    nativeBuildInputs = [ emscripten pkgs.cmake pkgs.python3 ];
    env = {
      SDL_SRC = "${sdlSrc}";
      ZLIB_SRC = "${zlibSrc}";
    };
    buildPhase = ''
      runHook preBuild
      ${setupEmCache "sdl3"}
      PREFIX=$PWD/prefix bash ${source}/mk/wasm/scripts/build-sdl3.sh
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      mkdir -p $out
      cp -a prefix/. $out/
      runHook postInstall
    '';
    dontStrip = true; # the host's strip does not know wasm objects
    meta = {
      description = "Static SDL3 and zlib for wasm32-emscripten";
      license = pkgs.lib.licenses.zlib;
      platforms = pkgs.lib.platforms.linux;
    };
  };

  gameWasm = pkgs.stdenv.mkDerivation {
    pname = "papyrus-legends-wasm";
    inherit version;
    src = source;
    dontConfigure = true;
    dontUseCmakeConfigure = true;
    nativeBuildInputs = [ emscripten pkgs.cmake pkgs.python3 ];
    buildPhase = ''
      runHook preBuild
      ${setupEmCache "papyrus-legends"}
      emcmake cmake -S . -B build \
        -DCMAKE_BUILD_TYPE=Release \
        -DPROJECT_VERSION_FULL='${version}' \
        -DCMAKE_INSTALL_PREFIX=$out \
        -DNUKED_OPL3_DIR=${nuked-opl3} \
        -DSDL3_INCLUDE_DIRS=${sdl3Wasm}/include \
        -DSDL3_LIBRARIES=${sdl3Wasm}/lib/libSDL3.a \
        -DZLIB_LIBRARIES=${sdl3Wasm}/lib/libz.a
      cmake --build build --parallel ''${NIX_BUILD_CORES:-1}
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      cmake --install build
      cp --no-preserve=mode ${../data/icons/papyrus-legends-64.png} $out/icon.png
      runHook postInstall
    '';
    dontStrip = true;
    meta = {
      description = "Papyrus Legends as a web page (WebAssembly)";
      platforms = pkgs.lib.platforms.linux;
    };
  };

  serveApp = {
    type = "app";
    program = toString (pkgs.writeShellScript "papyrus-legends-wasm-serve" ''
      export PKG=${gameWasm}
      export PATH=${pkgs.python3}/bin:${pkgs.xdg-utils}/bin:$PATH
      exec bash ${source}/mk/wasm/scripts/serve.sh "$@"
    '');
    meta.description = "Serve the WebAssembly build of Papyrus Legends and open it in a browser";
  };

in {
  inherit sdl3Wasm gameWasm serveApp;
}
