#!/usr/bin/env python3
"""Verify the upstream dispatch library's CPU-fallback contract on the host."""
import ctypes
import os
import pathlib
import platform
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / ".build/opencl-icd-loader"


def main():
    if platform.system() != "Darwin" or not (SOURCE / "CMakeLists.txt").exists():
        print("SKIP: build_opencl_loader_ios.sh must bootstrap the Khronos sources on macOS")
        return 77
    with tempfile.TemporaryDirectory(prefix="mosaic-opencl-contract-") as directory:
        build = pathlib.Path(directory) / "build"
        subprocess.run([
            "cmake", "-S", str(SOURCE), "-B", str(build), "-G", "Ninja",
            f"-DOPENCL_ICD_LOADER_HEADERS_DIR={ROOT / 'third_party/ANGLE/include'}",
            "-DENABLE_OPENCL_LAYERS=OFF", "-DBUILD_TESTING=OFF",
            "-DBUILD_SHARED_LIBS=ON", "-DCMAKE_BUILD_TYPE=Release",
        ], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(["cmake", "--build", str(build), "--parallel"],
                       check=True, stdout=subprocess.DEVNULL)
        # Only this process changes its vendor search path; never load a host ICD.
        vendors = pathlib.Path(directory) / "vendors"
        vendors.mkdir()
        os.environ["OCL_ICD_VENDORS"] = str(vendors)
        os.environ.pop("OCL_ICD_FILENAMES", None)
        cl = ctypes.CDLL(str(build / "libOpenCL.dylib"))
        cl.clGetPlatformIDs.argtypes = [ctypes.c_uint, ctypes.c_void_p,
                                       ctypes.POINTER(ctypes.c_uint)]
        cl.clGetPlatformIDs.restype = ctypes.c_int
        count = ctypes.c_uint(99)
        assert cl.clGetPlatformIDs(0, None, ctypes.byref(count)) == -1001
        assert count.value == 0
        assert cl.clGetPlatformIDs(0, None, None) == -30
        cl.clCreateBuffer.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_size_t,
                                     ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
        cl.clCreateBuffer.restype = ctypes.c_void_p
        error = ctypes.c_int(99)
        assert cl.clCreateBuffer(None, 1, 64, None, ctypes.byref(error)) is None
        assert error.value == -34
        print("OpenCL: absent platforms and invalid contexts return documented errors")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
