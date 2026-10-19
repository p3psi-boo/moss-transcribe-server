{ pkgs, nativeStdenv }:
nativeStdenv.mkDerivation {
  pname = "moss-service";
  version = "0.1.0-dev";
  src = pkgs.lib.fileset.toSource {
    root = ../.;
    fileset = pkgs.lib.fileset.unions [
      ../service/native ../src/transcript_parser.cpp ../src/transcript_parser.hpp
      ../third_party/http ../tests/service ../LICENSE ../NOTICE.md
    ];
  };
  strictDeps = true;
  cmakeDir = "../service/native";
  nativeBuildInputs = with pkgs; [ cmake ninja pkg-config python312 autoAddDriverRunpath ];
  buildInputs = with pkgs; [ openssl sqlite ];
  cmakeFlags = [ "-DMOSS_SERVICE_TESTS=ON" ];
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export MOSS_SERVICE_BINARY=$PWD/moss-service
    export MOSS_TEST_ENGINE=$PWD/moss-test-engine
    python3 ../tests/service/test_native.py
    runHook postCheck
  '';
  postInstall = ''
    install -Dm644 ../LICENSE $out/share/licenses/moss-service/LICENSE
    install -Dm644 ../NOTICE.md $out/share/licenses/moss-service/NOTICE.md
    install -Dm644 ../third_party/http/httplib.LICENSE $out/share/licenses/moss-service/httplib.LICENSE
    install -Dm644 ../third_party/http/json.LICENSE $out/share/licenses/moss-service/json.LICENSE
  '';
  meta = {
    description = "Native asynchronous HTTP API and durable queue for MOSS";
    license = pkgs.lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
    mainProgram = "moss-service";
  };
}
