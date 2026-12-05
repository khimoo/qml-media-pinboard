{
  description = "A local Qt Quick media pinboard";
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/ddb397fda8b255035d717e1d2b9170f57a8edfc7";

  outputs = { nixpkgs, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      eachSystem = nixpkgs.lib.genAttrs systems;
      packages = eachSystem (system:
        let pkgs = import nixpkgs { inherit system; };
        in {
          default = pkgs.stdenv.mkDerivation {
            pname = "qml-media-pinboard";
            version = "0.1.0";
            src = ./.;
            nativeBuildInputs = with pkgs; [ cmake ninja qt6.wrapQtAppsHook ];
            buildInputs = with pkgs.qt6; [
              qtbase qtdeclarative qtmultimedia qtimageformats qtwayland
            ];
            nativeCheckInputs = with pkgs; [ ffmpeg weston ];
            qtWrapperArgs = [ "--prefix PATH : ${pkgs.lib.makeBinPath [ pkgs.xdg-utils ]}" ];
            doCheck = true;
            checkPhase = ''
              runHook preCheck
              export FONTCONFIG_FILE=${pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; }}
              makeQtWrapper "$(command -v ctest)" "$PWD/ctest-with-qt"
              ./ctest-with-qt --output-on-failure -V
              runHook postCheck
            '';
          };
        });
    in {
      inherit packages;
      checks = eachSystem (system: { inherit (packages.${system}) default; });
    };
}
