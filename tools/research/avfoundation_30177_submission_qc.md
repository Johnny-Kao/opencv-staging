# PR #30177 — submission QC (2026-12-15)

## Gate result

AVFoundation-focused technical QC PASS; submission bundle prepared. No upstream push, comment, review resolution, or opencv_extra PR has been made.

- Upstream PR head: `fb589f62aec8019f62def1042d658ba6d873cf7e`
- Upstream base: `99eb7ceb8896ed5f5cdf2e9f9cf52132a2a8d5a0`
- Tested ARM64 staging HEAD: `7b11b6a9cdfbde50f4e3b9d244d7f7971cf425cf`
- Intel staging HEAD: `e1bb1df374d86dda911f84c25c39a71adb399f17` (same production/test files)
- Submission: [submission/30177-contract-audit](https://github.com/Johnny-Kao/opencv-staging/tree/submission/30177-contract-audit), HEAD `ab014d193e2b91d32b554a9087b3a0b0b26739ed`
- Two incremental commits on the current PR head: `ece5a23` Fix, `ab014d1` Test. Two files only; +143/-22. `git diff --check` and byte-for-byte source/test equivalence to tested staging PASS. All other differences from staging are the five research/CI files, excluded from submission.
- PR head/base verified unchanged; review decision CHANGES_REQUESTED; both latest review comments addressed in the prepared patch.

## Review requirements

| Review | Resolution | Evidence |
| --- | --- | --- |
| [Allocator overloads](https://github.com/opencv/opencv/pull/30177#discussion_r4917598751) | Delegate both allocate overloads to Mat::getStdAllocator; retain specialized deallocation | Direct getUMat(ACCESS_READ) and ROI, capture/Mat release, old-head expected failure |
| [180-degree sample](https://github.com/opencv/opencv/pull/30177#discussion_r4917619696) | Add separate 180-degree regression, check raw pixels before/after repeated rotation | 90/180 official tests PASS; Intel clone-removal mutation fails specifically as expected |
| Additional contract audit | Only rebind unconstrained empty or complete decoder-owned Mat; copy into caller-selected storage; handle construction exceptions | Preallocated and external padded Mat, named/temporary ROI, fixed-type Mat, custom allocator, reused Mat, Python NumPy output and retention |

## Validation evidence

- [Intel GC #49443695865](https://github.com/Johnny-Kao/opencv-staging/actions/runs/49443695865): successful fixture job, three builds, native contracts (H.264/MJPEG), four rotations, 3 official gtests, two previous-head negative controls, 40 benchmark runs, 180-degree mutation negative control. OpenCL runtime unavailable on that runner.
- Local Apple M5, ARM64, macOS 27.2.1, Xcode SDK 27.3; all three exact revisions built in matching Release configuration, AVFoundation ON, OpenCL ON, FFmpeg OFF (local FFmpeg 9 incompatibility), KleidiCV OFF (optional dependency download timeout), IPP OFF. Candidate and previous Python 3.12 + NumPy 2.2.6 built from source.
- ARM64: native UMat, ROI, writable aliases, seek, 64 retained frames and cross-thread release after closing capture PASS for H.264 and MJPEG. All four rotations PASS; official gtests 3/3 PASS. Python fresh output, preallocated destination, padded ROI, reuse, lifetime and 180-degree rotation PASS. Previous-head UMat, destination-storage and Python NumPy negative controls reproduced expected failures.
- Apple M5 OpenCL device initialized, useOpenCL true, UMat operation passed for both codecs. This is OpenCL-enabled functional coverage, not a traced guarantee that every operation dispatched a GPU kernel.
- ARM64 benchmark: 40/40 successful runs, 500 frames each, zero harness-reported corruption; sampled checksums consistent within each fixture. QC retest: 16 additional successful 1080p BGRA runs, 8000 measured frames, no corruption, same sampled checksum.
- Hosted ARM64 runner assignment failed before any steps; local native evidence replaces this missing environment, not a hosted CI pass. No redundant full GC rerun. Mutation control executed on Intel; not repeated locally.

## ARM64 performance (microseconds, median of four run medians)

| Resolution | Variant | Mode | Retrieve | Grab + retrieve |
| --- | --- | --- | ---: | ---: |
| 1080p | base | BGR | 301.167 | 934.667 |
| 1080p | previous | BGR | 292.990 | 903.781 |
| 1080p | previous | BGRA | 9.885 | 1098.080 |
| 1080p | candidate | BGR | 294.208 | 897.343 |
| 1080p | candidate | BGRA | 13.146 | 1261.065 |
| 4K | base | BGR | 2505.695 | 3434.300 |
| 4K | previous | BGR | 2526.835 | 3444.040 |
| 4K | previous | BGRA | 17.865 | 3553.845 |
| 4K | candidate | BGR | 2555.715 | 3446.635 |
| 4K | candidate | BGRA | 17.855 | 3557.950 |

4K retrieve is 140.3x faster than base BGR and unchanged relative to previous BGRA. Default BGR pair is -4.0% at 1080p and +0.36% at 4K vs base. BGRA whole-pair timing is slower than base BGR in this initial run (+34.9% at 1080p, +3.6% at 4K); no end-to-end speedup claimed.

Targeted QC retest of the initial 1080p previous-vs-candidate discrepancy: eight pairs, alternating order, identical fixture and binaries, no rebuild.

| 1080p BGRA | Previous | Candidate | Candidate change |
| --- | ---: | ---: | ---: |
| Retrieve (us) | 15.7707 | 14.7500 | -6.5% |
| Grab + retrieve (us) | 1333.490 | 1320.875 | -0.95% |

The initial 1080p degradation did not reproduce consistently; retain both sets of measurements rather than claim a performance improvement from the fix. BGRA is opt-in and removes OpenCV-side work, not necessarily overall decoding time.

## Separate opencv_extra submission

- Base 5.x: `8044e5099303044e14312b13557c0da98a379bee`; existing 90-degree file confirmed; 180-degree file absent.
- Local commit `8f1533d0e29ca8053bbd73be2e280ccdcdd0a685`, branch `submission/30177-rotation-180`, exactly one file: `testdata/highgui/video/rotated_metadata_180.mp4`.
- H.264, 640x480, 90 frames, non-square, rotation -180; 931910 bytes. SHA-256 `3ed30252f426d8c572e5fc0c0eb82b2b5175b3e43e95878b53a98e10d304cfdd`. Byte identical to the tested fixture. [Artifact in Intel GC](https://github.com/Johnny-Kao/opencv-staging/actions/runs/49443695865/artifacts/16835929928).
- No existing Johnny-Kao/opencv_extra fork found. Separate fixture commit prepared locally, not pushed. Publication must coordinate the two repositories so the new regression does not fail due to a missing data file.

## Remaining limits and release order

The new opt-in BGRA path deliberately allows aliases of the same decoded frame to observe writes. Caller-selected destinations preserve copy semantics; partial overlapping matrices retain documented Mat::copyTo limits. The finite retention tests do not prove a bound on long-running decoder memory. Native FFmpeg backend compatibility and exhaustive OpenCL kernel dispatch are outside this focused verification. No full cross-platform upstream CI has been run for this revision.

Publish the opencv_extra fixture first (or coordinate its PR with maintainer), then append the two clean commits to the unchanged PR head once the fixture is available to upstream tests. Do not push research/CI commits. If PR head/base changes, check differences before publishing.

## Proposed PR review response (not posted)

Thanks for catching these. Both allocator overloads now delegate to the standard allocator, and the new getUMat regression also checks ROI lifetime after the capture and original Mat are released. The 180-degree test checks the raw frame immediately after rotated retrieval; removing the clone now fails the test.

I also found that unconditional header assignment could replace caller-owned output storage, including preallocated Mat/ROI and NumPy arrays. The zero-copy path is now limited to unconstrained empty Mats and complete decoder-owned frames; other outputs keep copyTo semantics.

Intel macOS CI passed, and I verified the same code on Apple Silicon (M5), including Python output buffers and OpenCL-enabled UMat operations. The old head fails the new allocator/storage tests; the updated head passes. The 4K BGRA retrieve remains about 18 us, with no claim of end-to-end speedup. A separate opencv_extra change will supply the 180-degree sample.
