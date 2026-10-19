{
  description = "Locked C++ toolchain, native MOSS service and Pascal inference builds";

  inputs = {
    ggml-src = {
      url = "github:ggml-org/ggml/eced84c86f8b012c752c016f7fe789adea168e1e";
      flake = false;
    };
    nixpkgs.url = "github:NixOS/nixpkgs/b4fd65b198c599cbe814fcb9f42d25d021595ec9";
  };

  outputs = { self, nixpkgs, ggml-src }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; config.allowUnfree = true; };
      cuda = import ./nix/cuda.nix { inherit pkgs; };
      nativeStdenv = pkgs.gcc13Stdenv;
      commonTools = with pkgs; [ cmake ninja pkg-config python312 uv ];
      service = import ./nix/service.nix { inherit pkgs nativeStdenv; };
      cpu = import ./nix/inference.nix { inherit pkgs nativeStdenv cuda ggml-src; cudaSupport = false; };
      pascal = import ./nix/inference.nix { inherit pkgs nativeStdenv cuda ggml-src; cudaSupport = true; };
      mkShell = stdenv: extras: (pkgs.mkShell.override { inherit stdenv; }) {
        packages = commonTools ++ [ pkgs.openssl pkgs.sqlite ] ++ extras;
        UV_PYTHON = "${pkgs.python312}/bin/python3.12";
        UV_PYTHON_DOWNLOADS = "never";
        # Runtime libraries needed by manylinux development-tool wheels on NixOS.
        LD_LIBRARY_PATH = pkgs.lib.makeLibraryPath [ nativeStdenv.cc.cc.lib pkgs.zlib pkgs.libsndfile ];
      };
    in {
      packages.${system} = {
        default = service;
        moss-service = service;
        moss-transcribe-cpu = cpu;
        moss-transcribe-cuda = pascal;
      };
      checks.${system} = {
        native-service = service;
        inference-cpu = cpu;
        dependency-locks = pkgs.runCommand "moss-dependency-locks" {
          nativeBuildInputs = [ pkgs.python312 pkgs.uv ];
        } ''
          cp -r ${self} source
          chmod -R u+w source
          cd source
          export UV_PYTHON=${pkgs.python312}/bin/python3.12
          export UV_PYTHON_DOWNLOADS=never UV_CACHE_DIR=$TMPDIR/uv-cache
          uv lock --check --offline
          python3 scripts/check-dependencies.py
          uv export --locked --offline --only-group convert --no-header --emit-index-url --output-file "$TMPDIR/requirements.txt" > /dev/null
          cmp scripts/requirements.txt "$TMPDIR/requirements.txt"
          python3 -m unittest discover -s tests/tooling -v
          touch $out
        '';
      };
      devShells.${system} = {
        default = mkShell nativeStdenv [ ];
        cuda = (mkShell cuda.backendStdenv [ cuda.cuda_nvcc cuda.cccl cuda.cuda_cudart cuda.libcublas pkgs.autoAddDriverRunpath ]).overrideAttrs (_: {
          CUDACXX = "${cuda.cuda_nvcc}/bin/nvcc";
        });
      };
      # Generated build-dependencies.lock.json is compared against this in CI.
      dependencyVersions.${system} = {
        nixpkgs = nixpkgs.rev;
        compiler = nativeStdenv.cc.version;
        cudaHostCompiler = cuda.backendStdenv.cc.version;
        cmake = pkgs.cmake.version;
        ninja = pkgs.ninja.version;
        openssl = pkgs.openssl.version;
        sqlite = pkgs.sqlite.version;
        python = pkgs.python312.version;
        uv = pkgs.uv.version;
        cudaPackagingFix = "preserve-output-arrays-v1";
        cuda_nvcc = cuda.cuda_nvcc.version;
        cuda_cudart = cuda.cuda_cudart.version;
        cuda_cccl = cuda.cccl.version;
        libcublas = cuda.libcublas.version;
      };
    };
}
