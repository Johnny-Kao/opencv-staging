#include <opencv2/core.hpp>
#include <opencv2/core/ocl.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

struct Stats {
    double median = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
};

static double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = q * static_cast<double>(v.size() - 1);
    const size_t lo = static_cast<size_t>(pos);
    const size_t hi = std::min(lo + 1, v.size() - 1);
    const double frac = pos - static_cast<double>(lo);
    return v[lo] * (1.0 - frac) + v[hi] * frac;
}

static Stats summarize(const std::vector<double>& v) {
    return {percentile(v, 0.50), percentile(v, 0.95), percentile(v, 0.99)};
}

static uint64_t sample(const cv::Mat& m, int frame_index) {
    if (m.empty()) return 0;
    static const int pts[6][2] = {{1,1},{17,31},{53,97},{211,503},{401,911},{701,1531}};
    const int ch = m.channels();
    uint64_t s = 0;
    for (const auto& p : pts) {
        const int y = (p[0] + frame_index * 3) % m.rows;
        const int x = (p[1] + frame_index * 5) % m.cols;
        s = s * 1315423911u + m.ptr<unsigned char>(y)[x * ch];
    }
    return s;
}

struct RunResult {
    bool ok = false;
    std::string mode;
    int frames = 0;
    int type = -1;
    int corruption = 0;
    uint64_t checksum = 0;
    Stats grab;
    Stats retrieve;
    Stats pair;
};

static RunResult run_mode(const std::string& path, bool bgra, int warmup, int measured) {
    RunResult r;
    r.mode = bgra ? "bgra" : "bgr";

    cv::VideoCapture cap(path, cv::CAP_AVFOUNDATION);
    if (!cap.isOpened()) return r;

    if (bgra) {
        const int fourcc = cv::VideoWriter::fourcc('B', 'G', 'R', 'A');
        if (!cap.set(cv::CAP_PROP_FOURCC, fourcc)) return r;
        if (static_cast<int>(cap.get(cv::CAP_PROP_FOURCC)) != fourcc) return r;
    }

    cv::Mat frame;
    for (int i = 0; i < warmup; ++i) {
        if (!cap.grab()) return r;
        if (!cap.retrieve(frame) || frame.empty()) return r;
    }

    std::vector<double> grab_us;
    std::vector<double> retrieve_us;
    std::vector<double> pair_us;
    grab_us.reserve(measured);
    retrieve_us.reserve(measured);
    pair_us.reserve(measured);

    cv::Mat held;
    uint64_t held_sum = 0;
    int held_index = -1;

    for (int i = 0; i < measured; ++i) {
        const auto pair_start = Clock::now();

        const auto grab_start = Clock::now();
        const bool grabbed = cap.grab();
        const auto grab_end = Clock::now();
        if (!grabbed) break;

        const auto retrieve_start = Clock::now();
        const bool retrieved = cap.retrieve(frame);
        const auto retrieve_end = Clock::now();
        if (!retrieved || frame.empty()) break;

        const auto pair_end = Clock::now();

        grab_us.push_back(std::chrono::duration<double, std::micro>(grab_end - grab_start).count());
        retrieve_us.push_back(std::chrono::duration<double, std::micro>(retrieve_end - retrieve_start).count());
        pair_us.push_back(std::chrono::duration<double, std::micro>(pair_end - pair_start).count());

        const int logical_index = warmup + i;
        if (bgra && i == 30) {
            held = frame;
            held_sum = sample(held, logical_index);
            held_index = logical_index;
        }
        if (i == 31 && !held.empty() && sample(held, held_index) != held_sum) {
            ++r.corruption;
        }

        r.checksum ^= sample(frame, logical_index) + 0x9e3779b97f4a7c15ULL +
                      (r.checksum << 6) + (r.checksum >> 2);
        r.type = frame.type();
        ++r.frames;
    }

    r.grab = summarize(grab_us);
    r.retrieve = summarize(retrieve_us);
    r.pair = summarize(pair_us);

    const int expected_type = bgra ? CV_8UC4 : CV_8UC3;
    r.ok = r.frames >= measured - 5 && r.type == expected_type && r.corruption == 0;
    return r;
}

static void print_result(const RunResult& r) {
    std::cout
        << "{\"mode\":\"" << r.mode
        << "\",\"ok\":" << (r.ok ? "true" : "false")
        << ",\"frames\":" << r.frames
        << ",\"type\":" << r.type
        << ",\"corruption\":" << r.corruption
        << ",\"checksum\":" << r.checksum
        << ",\"grab_median_us\":" << r.grab.median
        << ",\"grab_p95_us\":" << r.grab.p95
        << ",\"grab_p99_us\":" << r.grab.p99
        << ",\"retrieve_median_us\":" << r.retrieve.median
        << ",\"retrieve_p95_us\":" << r.retrieve.p95
        << ",\"retrieve_p99_us\":" << r.retrieve.p99
        << ",\"pair_median_us\":" << r.pair.median
        << ",\"pair_p95_us\":" << r.pair.p95
        << ",\"pair_p99_us\":" << r.pair.p99
        << "}\n";
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: " << argv[0] << " <video.mp4> <bgr-first|bgra-first>\n";
        return 2;
    }

    const std::string path = argv[1];
    const std::string order = argv[2];
    if (order == "contract") {
        cv::VideoCapture cap(path, cv::CAP_AVFOUNDATION);
        CV_Assert(cap.isOpened());
        CV_Assert(cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('B','G','R','A')));
        CV_Assert(cap.set(cv::CAP_PROP_ORIENTATION_AUTO, false));
        cv::Mat frame, alias;
        CV_Assert(cap.read(frame) && frame.type() == CV_8UC4);
        const cv::Mat snapshot = frame.clone();
        cv::Mat preallocated(frame.size(), frame.type());
        unsigned char* address = preallocated.data;
        CV_Assert(cap.retrieve(preallocated));
        CV_Assert(preallocated.data == address && "caller-owned Mat must retain storage");
        CV_Assert(cv::norm(snapshot, preallocated, cv::NORM_INF) == 0);
        cv::Mat canvas(frame.rows, frame.cols * 2, frame.type(), cv::Scalar::all(0));
        const cv::Rect roi(0, 0, frame.cols, frame.rows);
        CV_Assert(cap.retrieve(canvas(roi)));
        CV_Assert(cv::norm(snapshot, canvas(roi), cv::NORM_INF) == 0);

        struct DelegatingAllocator final : cv::MatAllocator {
            mutable int allocations = 0;
            cv::UMatData* allocate(int dims, const int* sizes, int type, void* data, size_t* step,
                                   cv::AccessFlag flags, cv::UMatUsageFlags usage) const override {
                ++allocations;
                return cv::Mat::getStdAllocator()->allocate(dims, sizes, type, data, step, flags, usage);
            }
            bool allocate(cv::UMatData* u, cv::AccessFlag flags, cv::UMatUsageFlags usage) const override {
                return cv::Mat::getStdAllocator()->allocate(u, flags, usage);
            }
            void deallocate(cv::UMatData* u) const override {
                cv::Mat::getStdAllocator()->deallocate(u);
            }
        } allocator;
        cv::Mat custom;
        custom.allocator = &allocator;
        CV_Assert(cap.retrieve(custom));
        CV_Assert(custom.allocator == &allocator && allocator.allocations == 1);
        CV_Assert(cv::norm(snapshot, custom, cv::NORM_INF) == 0);
        unsigned char* customAddress = custom.data;

        cv::Mat held = frame;
        CV_Assert(cap.read(frame));
        CV_Assert(cap.retrieve(alias) && frame.data == alias.data);
        CV_Assert(held.data != frame.data && cv::norm(snapshot, held, cv::NORM_INF) == 0);
        CV_Assert(cap.retrieve(custom) && custom.data == customAddress);
        CV_Assert(cv::norm(frame, custom, cv::NORM_INF) == 0);
        cap.release();
        CV_Assert(cv::norm(snapshot, held, cv::NORM_INF) == 0);
        std::cout << "OutputArray storage, custom allocator, reused Mat: PASS\n";
        return 0;
    }
    if (order == "retention") {
        cv::VideoCapture cap(path, cv::CAP_AVFOUNDATION);
        CV_Assert(cap.isOpened());
        CV_Assert(cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('B','G','R','A')));
        std::vector<cv::Mat> frames;
        std::vector<cv::Mat> snapshots;
        cv::Mat frame;
        for (int i = 0; i < 64; ++i) {
            CV_Assert(cap.read(frame));
            frames.push_back(frame);
            snapshots.push_back(frame.clone());
        }
        cap.release();
        frame.release();
        std::thread consumer([&] {
            for (size_t i = 0; i < frames.size(); ++i) {
                CV_Assert(cv::norm(frames[i], snapshots[i], cv::NORM_INF) == 0);
                frames[i].release();
            }
        });
        consumer.join();
        std::cout << "64 retained frames, cross-thread release after capture close: PASS\n";
        return 0;
    }
    if (order == "umat") {
        cv::VideoCapture cap(path, cv::CAP_AVFOUNDATION);
        CV_Assert(cap.isOpened());
        CV_Assert(cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('B','G','R','A')));
        CV_Assert(cap.set(cv::CAP_PROP_ORIENTATION_AUTO, false));
        cv::Mat frame, next;
        CV_Assert(cap.read(frame) && frame.type() == CV_8UC4);
        const cv::Mat snapshot = frame.clone();
        const cv::Rect roi(3, 5, 31, 17);
        cv::UMat whole = frame.getUMat(cv::ACCESS_READ);
        cv::UMat cropped = frame(roi).getUMat(cv::ACCESS_READ);
        CV_Assert(cv::norm(snapshot, whole.getMat(cv::ACCESS_READ), cv::NORM_INF) == 0);
        CV_Assert(cv::norm(snapshot(roi), cropped.getMat(cv::ACCESS_READ), cv::NORM_INF) == 0);
        frame.release();
        CV_Assert(cap.read(next));
        cap.release();
        next.release();
        CV_Assert(cv::norm(snapshot, whole.getMat(cv::ACCESS_READ), cv::NORM_INF) == 0);
        whole.release();
        CV_Assert(cv::norm(snapshot(roi), cropped.getMat(cv::ACCESS_READ), cv::NORM_INF) == 0);
        std::cout << "UMat, ROI and lifetime: PASS\n";
        if (cv::ocl::useOpenCL()) {
            cv::UMat inverted;
            cv::bitwise_not(cropped, inverted);
            cv::ocl::finish();
            cv::Mat expected;
            cv::bitwise_not(snapshot(roi), expected);
            CV_Assert(cv::norm(expected, inverted.getMat(cv::ACCESS_READ), cv::NORM_INF) == 0);
            std::cout << "OpenCL enabled, UMat operation: PASS\n";
        } else {
            std::cout << "OpenCL runtime unavailable or disabled: NOT VERIFIED\n";
        }
        return 0;
    }
    if (order == "writable") {
        cv::VideoCapture cap(path, cv::CAP_AVFOUNDATION), control(path, cv::CAP_AVFOUNDATION);
        CV_Assert(cap.isOpened() && control.isOpened());
        const int bgra = cv::VideoWriter::fourcc('B','G','R','A');
        CV_Assert(cap.set(cv::CAP_PROP_FOURCC, bgra) && control.set(cv::CAP_PROP_FOURCC, bgra));
        CV_Assert(cap.set(cv::CAP_PROP_ORIENTATION_AUTO, false) && control.set(cv::CAP_PROP_ORIENTATION_AUTO, false));
        cv::Mat held, heldSnapshot;
        for (int i = 0; i < 20; ++i) {
            cv::Mat frame, reference, again;
            CV_Assert(cap.read(frame) && control.read(reference));
            CV_Assert(frame.type() == CV_8UC4 && cv::norm(frame, reference, cv::NORM_INF) == 0);
            if (!held.empty()) CV_Assert(cv::norm(held, heldSnapshot, cv::NORM_INF) == 0);
            frame.at<cv::Vec4b>(0, 0)[0] ^= 255;
            frame.at<cv::Vec4b>(frame.rows - 1, frame.cols - 1)[2] ^= 255;
            CV_Assert(cap.retrieve(again) && frame.data == again.data);
            CV_Assert(cv::norm(frame, again, cv::NORM_INF) == 0);
            CV_Assert(cv::norm(frame, reference, cv::NORM_INF) > 0);
            if (i == 0) { held = frame; heldSnapshot = frame.clone(); }
        }
        CV_Assert(cap.set(cv::CAP_PROP_POS_FRAMES, 0) && control.set(cv::CAP_PROP_POS_FRAMES, 0));
        cv::Mat afterSeek, clean;
        CV_Assert(cap.read(afterSeek) && control.read(clean));
        CV_Assert(cv::norm(afterSeek, clean, cv::NORM_INF) == 0);
        CV_Assert(cv::norm(held, heldSnapshot, cv::NORM_INF) == 0);
        cap.release();
        CV_Assert(cv::norm(held, heldSnapshot, cv::NORM_INF) == 0);
        std::cout << "writable alias, 20 frames, seek, release: PASS\n";
        return 0;
    }
    if (order == "rotation") {
        cv::VideoCapture cap(path, cv::CAP_AVFOUNDATION);
        CV_Assert(cap.isOpened());
        CV_Assert(cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('B','G','R','A')));
        const int angle = static_cast<int>(cap.get(cv::CAP_PROP_ORIENTATION_META));
        const int normalized = (angle % 360 + 360) % 360;
        CV_Assert(normalized == 0 || normalized == 90 || normalized == 180 || normalized == 270);
        CV_Assert(cap.set(cv::CAP_PROP_ORIENTATION_AUTO, false));
        CV_Assert(cap.grab());
        cv::Mat raw, again, first, second, expected;
        CV_Assert(cap.retrieve(raw) && cap.retrieve(again));
        CV_Assert(raw.data == again.data && raw.type() == CV_8UC4);
        cv::Mat snapshot = raw.clone();
        if (normalized == 0) expected = snapshot;
        else cv::rotate(snapshot, expected, normalized == 90 ? cv::ROTATE_90_CLOCKWISE :
                        normalized == 180 ? cv::ROTATE_180 : cv::ROTATE_90_COUNTERCLOCKWISE);
        CV_Assert(cap.set(cv::CAP_PROP_ORIENTATION_AUTO, true));
        CV_Assert(cap.retrieve(first));
        cv::Mat firstSnapshot = first.clone();
        CV_Assert(cap.retrieve(second));
        CV_Assert(first.size() == expected.size() && second.size() == expected.size());
        CV_Assert(cv::norm(expected, first, cv::NORM_INF) == 0);
        CV_Assert(cv::norm(expected, second, cv::NORM_INF) == 0);
        CV_Assert(cv::norm(firstSnapshot, first, cv::NORM_INF) == 0);
        CV_Assert(cv::norm(snapshot, raw, cv::NORM_INF) == 0);
        CV_Assert(normalized == 0 ? first.data == second.data : first.data != second.data);
        std::cout << "rotation=" << normalized << " PASS\n";
        return 0;
    }
    constexpr int warmup = 60;
    constexpr int measured = 500;

    RunResult first;
    RunResult second;
    if (order == "bgr-only") {
        first = run_mode(path, false, warmup, measured);
        print_result(first);
        return first.ok ? 0 : 10;
    } else if (order == "bgra-only") {
        first = run_mode(path, true, warmup, measured);
        print_result(first);
        return first.ok ? 0 : 10;
    } else if (order == "bgr-first") {
        first = run_mode(path, false, warmup, measured);
        second = run_mode(path, true, warmup, measured);
    } else if (order == "bgra-first") {
        first = run_mode(path, true, warmup, measured);
        second = run_mode(path, false, warmup, measured);
    } else {
        return 3;
    }

    print_result(first);
    print_result(second);

    const RunResult& bgr = first.mode == "bgr" ? first : second;
    const RunResult& bgra = first.mode == "bgra" ? first : second;

    const double retrieve_speedup =
        bgra.retrieve.median > 0.0 ? bgr.retrieve.median / bgra.retrieve.median : 0.0;
    const double grab_ratio =
        bgra.grab.median > 0.0 ? bgr.grab.median / bgra.grab.median : 0.0;
    const double pair_speedup =
        bgra.pair.median > 0.0 ? bgr.pair.median / bgra.pair.median : 0.0;

    std::cout
        << "{\"order\":\"" << order
        << "\",\"retrieve_speedup_bgr_over_bgra\":" << retrieve_speedup
        << ",\"grab_ratio_bgr_over_bgra\":" << grab_ratio
        << ",\"pair_speedup_bgr_over_bgra\":" << pair_speedup
        << "}\n";

    return (first.ok && second.ok) ? 0 : 10;
}
