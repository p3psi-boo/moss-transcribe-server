{ pkgs, nativeStdenv, cuda, ggml-src, cudaSupport }:
let
  stdenv = if cudaSupport then cuda.backendStdenv else nativeStdenv;
in stdenv.mkDerivation {
  pname = "moss-transcribe-${if cudaSupport then "cuda" else "cpu"}";
  version = "0.1.0-dev";
  src = pkgs.lib.fileset.toSource {
    root = ../.;
    fileset = pkgs.lib.fileset.unions [
      ../CMakeLists.txt ../src ../include ../third_party/dr_wav.h
      ../LICENSE ../NOTICE.md ../tests/CMakeLists.txt
      (pkgs.lib.fileset.fileFilter (file:
        file.hasExt "cpp" || file.hasExt "hpp" || file.hasExt "h" || file.hasExt "wav"
      ) ../tests)
    ];
  };
  strictDeps = true;
  postPatch = ''
    rm -rf third_party/ggml
    cp -r ${ggml-src} third_party/ggml
    chmod -R u+w third_party/ggml
  '';
  nativeBuildInputs = with pkgs; [ cmake ninja pkg-config ]
    ++ lib.optionals cudaSupport [ cuda.cuda_nvcc autoAddDriverRunpath ];
  buildInputs = pkgs.lib.optionals cudaSupport [ cuda.cccl cuda.cuda_cudart cuda.libcublas ];
  cmakeFlags = [
    "-DMT_BUILD_TESTS=ON"
    "-DBUILD_SHARED_LIBS=OFF"
    "-DGGML_NATIVE=OFF"
    "-DGGML_OPENMP=OFF"
  ] ++ pkgs.lib.optionals cudaSupport [
    "-DMT_GGML_CUDA=ON"
    "-DCMAKE_CUDA_ARCHITECTURES=61"
    "-DGGML_CUDA_FORCE_MMQ=ON"
  ];
  # GPU execution needs the host's driver/devices; never fake that in a sandbox.
  doCheck = !cudaSupport;
  checkPhase = ''
    runHook preCheck
    MTD_DEVICE=cpu ctest -LE model --output-on-failure
    runHook postCheck
  '';
  installPhase = ''
    runHook preInstall
    install -Dm755 moss-transcribe $out/bin/moss-transcribe
    install -Dm644 ../LICENSE $out/share/licenses/moss-transcribe/LICENSE
    install -Dm644 ../NOTICE.md $out/share/licenses/moss-transcribe/NOTICE.md
    runHook postInstall
  '';
  meta = {
    description = "MOSS inference ${if cudaSupport then "for Pascal sm_61" else "CPU reference"}";
    license = pkgs.lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
    mainProgram = "moss-transcribe";
  };
}
