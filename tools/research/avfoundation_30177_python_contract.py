"""Run against an explicitly selected staging build, never an installed wheel."""
import os
import sys
from pathlib import Path

import cv2 as cv
import numpy as np

build = Path(os.environ["OPENCV_CONTRACT_BUILD"]).resolve()
assert Path(cv.__file__).resolve().is_relative_to(build), cv.__file__
print("cv2:", cv.__file__, cv.__version__, "numpy:", np.__version__, flush=True)


def open_bgra(path):
    cap = cv.VideoCapture(path, cv.CAP_AVFOUNDATION)
    assert cap.isOpened(), path
    assert cap.getBackendName() == "AVFOUNDATION"
    assert cap.set(cv.CAP_PROP_FOURCC, cv.VideoWriter_fourcc(*"BGRA"))
    assert cap.set(cv.CAP_PROP_ORIENTATION_AUTO, 0)
    return cap


def check_destination(call, destination, reference):
    ptr = destination.__array_interface__["data"][0]
    ok, result = call(destination)
    assert ok and result is not None
    assert np.shares_memory(result, destination), "caller-owned NumPy storage was replaced"
    assert result.__array_interface__["data"][0] == ptr
    np.testing.assert_array_equal(destination, reference)
    np.testing.assert_array_equal(result, reference)


def contract(path):
    cap = open_bgra(path)
    assert cap.grab()
    ok, frame = cap.retrieve()
    assert ok and frame.dtype == np.uint8 and frame.shape == (480, 640, 4)
    reference = frame.copy()
    dst = np.zeros_like(frame)
    check_destination(cap.retrieve, dst, reference)

    # A padded writable ROI should update its parent without touching padding.
    parent = np.full((480, 664, 4), 0xA5, np.uint8)
    roi = parent[:, 8:648]
    check_destination(cap.retrieve, roi, reference)
    assert np.all(parent[:, :8] == 0xA5)
    assert np.all(parent[:, 648:] == 0xA5)

    other = open_bgra(path)
    ok, expected = other.read()
    assert ok
    other.release()
    cap.release()
    np.testing.assert_array_equal(frame, reference)

    cap = open_bgra(path)
    check_destination(cap.read, dst, expected)
    assert cap.grab()
    ok, second = cap.retrieve()
    assert ok
    check_destination(cap.retrieve, dst, second)
    cap.release()
    np.testing.assert_array_equal(frame, reference)
    print(path, "Python fresh output, preallocation, padded ROI, reuse and lifetime: PASS")


for path in sys.argv[1:]:
    contract(path)

cap = open_bgra("/tmp/rotation-180.mp4")
assert abs(int(cap.get(cv.CAP_PROP_ORIENTATION_META))) == 180
assert cap.grab()
ok, raw = cap.retrieve()
assert ok
reference = raw.copy()
assert cap.set(cv.CAP_PROP_ORIENTATION_AUTO, 1)
expected = np.ascontiguousarray(reference[::-1, ::-1])
check_destination(cap.retrieve, np.empty_like(raw), expected)
np.testing.assert_array_equal(raw, reference)
cap.release()
print("Python 180-degree rotation: PASS")

print("OpenCL haveOpenCL:", cv.ocl.haveOpenCL(), flush=True)
cv.ocl.setUseOpenCL(True)
print("OpenCL useOpenCL:", cv.ocl.useOpenCL(), flush=True)
if cv.ocl.useOpenCL():
    device = cv.ocl.Device_getDefault()
    print("OpenCL device:", device.name(), "type:", device.type(), flush=True)
    print("OpenCL runtime enabled; native UMat test supplies decoder-buffer coverage")
else:
    print("OpenCL runtime unavailable: NOT VERIFIED")
