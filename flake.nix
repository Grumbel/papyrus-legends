{
  description = "Papyrus Legends: IndyCar Racing and NASCAR Racing on Linux with SDL3 and OpenGL";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      forLinux = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];
    in {
      packages = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          nuked-opl3 = pkgs.fetchFromGitHub {
            owner = "nukeykt";
            repo = "Nuked-OPL3";
            rev = "267ec689abd2792469698a85bec1ebb4d57254ce";
            hash = "sha256-Fj1rY3bX6nPJVT1cw8F+0MS9KjZnUqOKoWNOhJ4oCO0=";
          };
          papyrus-legends = pkgs.stdenv.mkDerivation {
            pname = "papyrus-legends";
            version = "0.1.0";
            src = ./src;
            strictDeps = true;
            nativeBuildInputs = [ pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 pkgs.unicorn pkgs.libepoxy pkgs.openxr-loader pkgs.zlib ];
            buildPhase = ''
              runHook preBuild
              modules="sdl3 unicorn epoxy openxr zlib"
              "$CC" -O2 -std=c17 -Wall -Wextra -I${nuked-opl3} $(pkg-config --cflags $modules) \
                -o papyrus-legends *.c ${nuked-opl3}/opl3.c $(pkg-config --libs $modules) -lm
              runHook postBuild
            '';
            installPhase = ''
              runHook preInstall
              install -Dm755 papyrus-legends "$out/bin/papyrus-legends"
              runHook postInstall
            '';
            # SteamVR needs these libraries. vr.c loads them from the RUNPATH.
            postFixup = ''
              patchelf --add-rpath ${pkgs.lib.makeLibraryPath [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ]} \
                "$out/bin/papyrus-legends"
            '';
            meta.mainProgram = "papyrus-legends";
          };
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
        in {
          inherit papyrus-legends;
          papyrus-legends-dosbox = dosbox;
          default = papyrus-legends;
        });
      devShells = forLinux (system:
        let pkgs = nixpkgs.legacyPackages.${system};
        in {
          default = pkgs.mkShell {
            inputsFrom = [ self.packages.${system}.papyrus-legends ];
            packages = [ (pkgs.python3.withPackages (p: [ p.capstone p.numpy p.pillow p.unicorn ])) ];
          };
        });
    };
}
