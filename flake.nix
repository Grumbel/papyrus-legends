# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
{
  description = "Papyrus Legends: IndyCar Racing and NASCAR Racing with SDL3 and OpenGL";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      forLinux = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];
      perSystem = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          # VERSION is the only place the version is written. A -dev version
          # gains .<revCount>+g<shortRev> (0 when the clone is shallow).
          versionBase = nixpkgs.lib.fileContents ./VERSION;
          version =
            if nixpkgs.lib.hasInfix "-dev" versionBase
            then "${versionBase}.${toString (self.revCount or 0)}+g${self.shortRev or self.dirtyShortRev or "dirty"}"
            else versionBase;
          # Only what the programs are made of, so that a change to the
          # website or the documentation builds none of them again.
          source = pkgs.lib.fileset.toSource {
            root = ./.;
            fileset = pkgs.lib.fileset.unions [ ./CMakeLists.txt ./VERSION ./LICENSES ./src ./mk ];
          };
          nuked-opl3 = pkgs.fetchFromGitHub {
            owner = "nukeykt";
            repo = "Nuked-OPL3";
            rev = "267ec689abd2792469698a85bec1ebb4d57254ce";
            hash = "sha256-Fj1rY3bX6nPJVT1cw8F+0MS9KjZnUqOKoWNOhJ4oCO0=";
          };
          notices = import ./nix/notices.nix { inherit pkgs nuked-opl3; };
          runtimeLibraries = pkgs.lib.makeLibraryPath [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
          win = import ./nix/windows.nix { inherit pkgs version source nuked-opl3 notices; };
          wasm = import ./nix/wasm.nix {
            inherit pkgs version source nuked-opl3;
            zlibSrc = pkgs.srcOnly pkgs.zlib;
            sdlSrc = pkgs.sdl3.src;
            sdlVersion = pkgs.sdl3.version;
          };
          r36s = import ./nix/r36s.nix { inherit pkgs version source nuked-opl3 notices; };
          site = import ./nix/site.nix {
            inherit pkgs self version;
            packages = {
              papyrus-legends-win64-zip = win.win64Zip;
              papyrus-legends-r36s-portmaster-zip = r36s.portmasterZip;
              papyrus-legends-wasm = wasm.gameWasm;
            };
          };
          launcher = import ./nix/launcher.nix { inherit pkgs; game = "papyrus-legends"; };
          papyrus-legends = pkgs.stdenv.mkDerivation {
            pname = "papyrus-legends";
            inherit version;
            src = source;
            strictDeps = true;
            nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 pkgs.openxr-loader pkgs.zlib ];
            cmakeFlags = [ "-DPROJECT_VERSION_FULL=${version}" "-DNUKED_OPL3_DIR=${nuked-opl3}" ];
            postInstall = launcher.install;
            # SteamVR needs these libraries. vr.c loads them from the RUNPATH.
            postFixup = ''
              patchelf --add-rpath ${runtimeLibraries} "$out/bin/papyrus-legends"
            '';
            meta = {
              mainProgram = "papyrus-legends";
              license = pkgs.lib.licenses.gpl3Plus;
            };
          };
          # For graphics chips without OpenGL 3.3, such as that of the R36S.
          papyrus-legends-gles = papyrus-legends.overrideAttrs (old: {
            pname = "papyrus-legends-gles";
            buildInputs = old.buildInputs ++ [ pkgs.libglvnd ];
            cmakeFlags = old.cmakeFlags ++ [ "-DPAPYRUS_GLES=ON" "-DPAPYRUS_OPENXR=OFF" ];
          });
          dosbox = pkgs.writeShellApplication {
            name = "papyrus-legends-dosbox";
            runtimeInputs = [ pkgs.dosbox-x ];
            text = ''
              program=
              for name in INDYCAR.EXE NASCAR2.EXE NASCAR.EXE; do
                if [[ $# == 1 && -z "$program" && -f "$1/$name" ]]; then
                  program=$name
                fi
              done
              if [[ -z "$program" ]]; then
                echo "Usage: papyrus-legends-dosbox GAME_DIRECTORY (runs the original in DOSBox-X)" >&2
                exit 2
              fi
              cd -- "$1"
              exec dosbox-x -defaultconf -fastlaunch -exit -c 'mount c .' -c 'c:' -c "$program"
            '';
          };
          dev = import ./nix/dev-commands.nix {
            inherit pkgs;
            game = "papyrus-legends";
            cmakeFlags = [ "-DNUKED_OPL3_DIR=${nuked-opl3}" ];
            libraries = [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ];
          };
          packages = {
            default = papyrus-legends;
            inherit papyrus-legends papyrus-legends-gles;
            papyrus-legends-dosbox = dosbox;
            papyrus-legends-win64 = win.win64;
            papyrus-legends-win64-zip = win.win64Zip;
            papyrus-legends-wasm = wasm.gameWasm;
            papyrus-legends-r36s = r36s.r36s;
            papyrus-legends-r36s-portmaster = r36s.portmaster;
            papyrus-legends-r36s-portmaster-zip = r36s.portmasterZip;
          };
        in {
          packages = packages // site.packages // {
            sdl3-wasm = wasm.sdl3Wasm;
            arkos-sysroot = r36s.sysroot;
            sdl3-r36s = r36s.sdl3;
          };
          apps = site.apps // {
            papyrus-legends-wasm = wasm.serveApp;
            papyrus-legends-win64 = win.win64App;
          };
          # `nix flake check` builds every program.
          checks = removeAttrs packages [ "default" ] // import ./nix/checks.nix {
            inherit pkgs self version;
            programs = { papyrus-legends = papyrus-legends; };
          };
          devShells.default = pkgs.mkShell {
            inputsFrom = [ papyrus-legends ];
            inherit (dev) shellHook;
            # Unicorn is for tests/cpu.sh only.
            packages = dev.packages ++ [ pkgs.unicorn (pkgs.python3.withPackages (p: [ p.capstone p.numpy p.pillow p.unicorn ])) ];
          };
        });
      output = name: nixpkgs.lib.mapAttrs (_: outputs: outputs.${name}) perSystem;
    in {
      packages = output "packages";
      apps = output "apps";
      checks = output "checks";
      devShells = output "devShells";
    };
}
