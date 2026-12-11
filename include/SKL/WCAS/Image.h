#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include <algorithm>
#include <array>
#include <type_traits>
#include <vector>

namespace skl::wcas {

/// Double-precision screen coordinate.
struct Point2d {
    double x = 0.0;
    double y = 0.0;

    friend constexpr Point2d operator+(Point2d a, const Point2d &b) noexcept { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Point2d operator-(Point2d a, const Point2d &b) noexcept { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Point2d operator*(Point2d a, double scale) noexcept { return {a.x * scale, a.y * scale}; }
};

/// Integer screen coordinate.
struct Point2i {
    int32_t x = 0;
    int32_t y = 0;
};

/// Integer width/height pair.
struct Size {
    int32_t width = 0;
    int32_t height = 0;

    friend bool operator==(const Size &, const Size &) = default;
};

/// Integer rectangle.
struct Rect {
    using value_type = int32_t;

    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;

    constexpr Rect() = default;
    constexpr Rect(int32_t x_, int32_t y_, int32_t width_, int32_t height_)
        : x(x_)
        , y(y_)
        , width(width_)
        , height(height_) {}

    friend bool operator==(const Rect &, const Rect &) = default;

    /// Intersect with another rectangle.
    constexpr Rect &operator&=(const Rect &other) {
        const int32_t x1 = std::max(x, other.x);
        const int32_t y1 = std::max(y, other.y);
        const int32_t x2 = std::min(x + width, other.x + other.width);
        const int32_t y2 = std::min(y + height, other.y + other.height);
        x = x1;
        y = y1;
        width = std::max(0, x2 - x1);
        height = std::max(0, y2 - y1);
        return *this;
    }

    friend constexpr Rect operator&(Rect lhs, const Rect &rhs) { return lhs &= rhs; }
};

/// Three-channel 8-bit BGR value.
struct Vec3b {
    uint8_t val[3]{0, 0, 0};

    constexpr Vec3b() = default;
    constexpr Vec3b(uint8_t b, uint8_t g, uint8_t r)
        : val{b, g, r} {}

    constexpr uint8_t &operator[](int index) { return val[index]; }
    constexpr const uint8_t &operator[](int index) const { return val[index]; }
};

static_assert(sizeof(Vec3b) == 3, "Vec3b must remain tightly packed");

/// Three-channel color used to initialize images.
struct Scalar {
    uint8_t val[3]{0, 0, 0};

    constexpr Scalar() = default;
    constexpr Scalar(uint8_t b, uint8_t g, uint8_t r)
        : val{b, g, r} {}

    constexpr uint8_t &operator[](int index) { return val[index]; }
    constexpr const uint8_t &operator[](int index) const { return val[index]; }
};

/// Owning 8-bit image. The public surface only needs BGR8 (and optionally BGRA8).
class Image {
public:
    static constexpr int Bgr8 = 16;
    static constexpr int Bgra8 = 24;
    static constexpr int Depth8U = 0;

    Image() = default;

    Image(int rows, int cols, int type = Bgr8) { reset(rows, cols, type); }

    Image(int rows, int cols, int type, Scalar color) {
        reset(rows, cols, type);
        setTo(color);
    }

    [[nodiscard]] bool empty() const noexcept { return _rows <= 0 || _cols <= 0 || _bytes.empty(); }
    [[nodiscard]] int type() const noexcept { return _type; }
    [[nodiscard]] int depth() const noexcept { return Depth8U; }
    [[nodiscard]] int channels() const noexcept { return _type == Bgra8 ? 4 : 3; }
    [[nodiscard]] size_t total() const noexcept { return static_cast<size_t>(_rows) * static_cast<size_t>(_cols); }

    [[nodiscard]] uint8_t *data() noexcept { return _bytes.data(); }
    [[nodiscard]] const uint8_t *data() const noexcept { return _bytes.data(); }

    template<typename T>
    [[nodiscard]] T &at(int y, int x) {
        static_assert(std::is_same_v<T, Vec3b>, "Image::at currently supports Vec3b only");
        return *reinterpret_cast<Vec3b *>(
            _bytes.data() + static_cast<size_t>(y) * _stride + static_cast<size_t>(x) * sizeof(Vec3b));
    }

    template<typename T>
    [[nodiscard]] const T &at(int y, int x) const {
        static_assert(std::is_same_v<T, Vec3b>, "Image::at currently supports Vec3b only");
        return *reinterpret_cast<const Vec3b *>(
            _bytes.data() + static_cast<size_t>(y) * _stride + static_cast<size_t>(x) * sizeof(Vec3b));
    }

    [[nodiscard]] Image clone() const { return *this; }

    /// Crop by making an owning copy of the requested region.
    [[nodiscard]] Image operator()(const Rect &region) const {
        Rect clipped = region;
        clipped &= Rect{0, 0, _cols, _rows};
        if (clipped.width <= 0 || clipped.height <= 0) return {};
        Image out(clipped.height, clipped.width, _type);
        const size_t bytes_per_pixel = static_cast<size_t>(channels());
        for (int32_t y = 0; y < clipped.height; ++y) {
            memcpy(out.data() + static_cast<size_t>(y) * out._stride,
                data()
                    + static_cast<size_t>(clipped.y + y) * _stride
                    + static_cast<size_t>(clipped.x) * bytes_per_pixel,
                static_cast<size_t>(clipped.width) * bytes_per_pixel);
        }
        return out;
    }

    void release() noexcept {
        _bytes.clear();
        _rows = 0;
        _cols = 0;
        _stride = 0;
        rows = 0;
        cols = 0;
        step = {0, 0};
    }

    void setTo(const Scalar &color) { fill(Rect{0, 0, _cols, _rows}, color); }

    void fill(const Rect &region, const Scalar &color) {
        Rect clipped = region;
        clipped &= Rect{0, 0, _cols, _rows};
        if (clipped.width <= 0 || clipped.height <= 0) return;
        for (int32_t y = 0; y < clipped.height; ++y) {
            uint8_t *row = _bytes.data() + static_cast<size_t>(clipped.y + y) * _stride;
            for (int32_t x = 0; x < clipped.width; ++x) {
                uint8_t *pixel = row + static_cast<size_t>(clipped.x + x) * 3;
                pixel[0] = color[0];
                pixel[1] = color[1];
                pixel[2] = color[2];
            }
        }
    }

    [[nodiscard]] static Image zeros(int rows, int cols, int type = Bgr8) {
        return Image(rows, cols, type, Scalar{0, 0, 0});
    }

    int rows = 0;
    int cols = 0;
    std::array<size_t, 2> step{0, 0};

private:
    void reset(int rows_, int cols_, int type_) {
        release();
        _rows = rows_;
        _cols = cols_;
        _type = type_;
        if (_rows <= 0 || _cols <= 0) return;
        const size_t bytes_per_pixel = static_cast<size_t>(channels());
        _stride = static_cast<size_t>(_cols) * bytes_per_pixel;
        _bytes.assign(static_cast<size_t>(_rows) * _stride, 0);
        rows = _rows;
        cols = _cols;
        step = {_stride, bytes_per_pixel};
    }

    std::vector<uint8_t> _bytes;
    int _rows = 0;
    int _cols = 0;
    int _type = Bgr8;
    size_t _stride = 0;
};

}   // namespace skl::wcas
