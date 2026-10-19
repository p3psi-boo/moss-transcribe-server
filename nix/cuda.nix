{ pkgs }:
let
  # The pinned nixpkgs CUDA redist hook still converts output arrays to a string,
  # but its newer multiple-outputs hook expects arrays. Preserve array semantics
  # in both consumers; do not disable dependency propagation or ELF fixups.
  preserveOutputArrays = drv: drv.overrideAttrs (old: {
    postUnpack = (old.postUnpack or "") + ''
      fixupPropagatedBuildOutputsForMultipleOutputs() { return 0; }
      fixupCudaPropagatedBuildOutputsToOut() {
        local output
        mkdir -p "$out/nix-support"
        for output in "''${propagatedBuildOutputs[@]}"; do
          printWords "''${!output}" >> "$out/nix-support/propagated-build-inputs"
        done
      }
    '';
  });
in pkgs.cudaPackages_12_6.overrideScope (_final: previous: {
  cuda_nvcc = preserveOutputArrays previous.cuda_nvcc;
  cuda_cudart = preserveOutputArrays previous.cuda_cudart;
  cccl = preserveOutputArrays previous.cccl;
  libcublas = preserveOutputArrays previous.libcublas;
})
