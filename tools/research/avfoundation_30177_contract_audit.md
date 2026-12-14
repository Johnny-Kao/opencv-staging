# AVFoundation BGRA — contract audit (PR #30177)

Scope: upstream base 99eb7ceb8896ed5f5cdf2e9f9cf52132a2a8d5a0, submitted head fb589f62aec8019f62def1042d658ba6d873cf7e and staging predecessor 0145c130e22c9b94561c5ba980aa783c62ee5804. BGRA is a new explicit opt-in mode; existing modes must retain their semantics.

## Source-level findings

| Contract | Evidence | Candidate policy |
| --- | --- | --- |
| Caller-selected destination storage | core/src/copy.cpp: Mat::copyTo calls OutputArray::create, preserving matching storage; core/src/matrix_wrap.cpp: assign(Mat) replaces the MAT header | Copy to preallocated Mat, ROI and externally backed Mat. |
| Fixed type/size | core/include/opencv2/core/mat.inl.hpp sets FIXED_TYPE/FIXED_SIZE; assign(Mat) does not check these flags | Never rebind constrained OutputArray. |
| Custom allocator (including Python NumPy) | Mat::create uses the explicit/default allocator; pyopencv_to sets NumpyAllocator even for empty output; pyopencv_from copies when allocator differs | Preserve explicit/custom allocator; Python zero-copy is not promised. |
| Normal reused Mat | Previous benchmark released the output every iteration, hiding a fresh-Mat-only implementation | Rebind a complete AVFoundation-owned frame, identified by actual UMatData allocator and full buffer layout; retain old referenced frames. |
| Derived views and reshapes | Mat::operator= changes data/header/allocator; Mat views share UMatData | Only rebind full decoder-backed CV_8UC4 Mats, not partial views or reshapes. |
| Rotation | VideoCaptureBase::applyMetadataRotation rotates OutputArray in place; 180-degree rotation can mutate source | Clone on rebind when rotation is enabled; use copy semantics for caller-owned destinations. |
| UMat conversion | Mat::getUMat allocates wrapper UMatData and retains originalUMatData | Delegate allocation to standard allocator; keep CVPixelBuffer-specific deallocation. |
| Exception safety | Retain and lock preceded Mat/UMatData allocation | Release/unlock if construction throws. |
| Apple ownership | AVAssetReaderOutput.alwaysCopiesSampleData defaults true; read/write lock used | Do not disable sample-data copying. Zero-copy refers only to avoiding OpenCV-side copy. |

Explicit trade-off: a full decoder-backed Mat in BGRA mode is a shared, writable view for one grab. Reusing its header on the next grab replaces it, while other references retain the old pixels. Deliberately writing into an alias is not isolation. Ordinary caller-owned destinations retain copy semantics. This differs from BGR's ordinary Mat reuse, which can overwrite the pixels observed by shallow copies.

## Verification

- Candidate and submitted-head negative controls: caller-owned Mat and getUMat failures.
- Formal regression: preallocated storage, named/temporary ROI, fixed typed Mat and depth conversion, externally allocated padded rows, normal Mat reuse, retained frames, mode changes, 90/180-degree rotation.
- Native harness: custom allocator, repeated Mat reuse, 64 retained frames, cross-thread release after capture close, UMat/ROI lifetime and OpenCL-enabled operation where runtime available.
- Mutation: removing the rotation clone must fail the 180-degree test.
- Performance: repeated retrieval into the same Mat (no release between frames), matched base/submitted/candidate; 1080p/4K. Compare within the same runner, not against historical ARM64 figures.
- Previous ARM64 run was cancelled twice before any steps executed because hosted capacity was unavailable. Intel runner is an independent functional fallback; Apple Silicon performance still needs a native ARM64 confirmation.

## Remaining limitations

Static audit is not native verification. Python binding behavior is supported by the custom-allocator path but direct Python execution is not yet tested. OpenCL runtime availability and actual GPU execution must be reported separately. Retention test does not establish a long-run memory bound. Seek-before-grab and stale output after retrieve failure involve existing backend/common VideoCapture behavior and require baseline comparison rather than unrelated fixes. Explicit overlapping caller destinations remain subject to Mat::copyTo's documented partial-overlap limitation. No upstream change or opencv_extra submission until verification and scope review.
