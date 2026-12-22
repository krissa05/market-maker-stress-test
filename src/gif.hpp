// Writes animated GIF files: a small pixel canvas, plus the LZW compression that the format requires.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

struct Canvas {
    int width, height;
    std::vector<std::uint8_t> pixels;                     // palette numbers
    Canvas(int w, int h) : width(w), height(h), pixels((std::size_t)(w * h), 0) {}
    void set(int x, int y, std::uint8_t c) { if (x >= 0 && y >= 0 && x < width && y < height) pixels[(std::size_t)(y * width + x)] = c; }
    void box(int x, int y, int w, int h, std::uint8_t c) { for (int j = y; j < y + h; ++j) for (int i = x; i < x + w; ++i) set(i, j, c); }
    void line(int x0, int y0, int x1, int y1, std::uint8_t c) {
        const int steps = std::max({std::abs(x1 - x0), std::abs(y1 - y0), 1});
        for (int i = 0; i <= steps; ++i) box(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, 2, 2, c);
    }
    // Letters are 5 x 7 dots, one number per column with the top dot in the lowest bit.
    void text(int x, int y, const std::string& s, std::uint8_t c, int scale = 2) {
        for (char ch : s) {
            const auto g = glyph(ch);
            for (int i = 0; i < 5; ++i) for (int j = 0; j < 7; ++j) if (g[(std::size_t)i] >> j & 1) box(x + i * scale, y + j * scale, scale, scale, c);
            x += 6 * scale;
        }
    }
    static std::array<std::uint8_t, 5> glyph(char c) {
        static const std::unordered_map<char, std::array<std::uint8_t, 5>> font{
            {'0', {62, 81, 73, 69, 62}}, {'1', {0, 66, 127, 64, 0}}, {'2', {66, 97, 81, 73, 70}}, {'3', {33, 65, 69, 75, 49}}, {'4', {24, 20, 18, 127, 16}},
            {'5', {39, 69, 69, 69, 57}}, {'6', {60, 74, 73, 73, 48}}, {'7', {1, 113, 9, 5, 3}}, {'8', {54, 73, 73, 73, 54}}, {'9', {6, 73, 73, 41, 30}},
            {'A', {126, 17, 17, 17, 126}}, {'B', {127, 73, 73, 73, 54}}, {'C', {62, 65, 65, 65, 34}}, {'D', {127, 65, 65, 34, 28}}, {'E', {127, 73, 73, 73, 65}},
            {'F', {127, 9, 9, 9, 1}}, {'G', {62, 65, 73, 73, 122}}, {'H', {127, 8, 8, 8, 127}}, {'I', {0, 65, 127, 65, 0}}, {'J', {32, 64, 65, 63, 1}},
            {'K', {127, 8, 20, 34, 65}}, {'L', {127, 64, 64, 64, 64}}, {'M', {127, 2, 12, 2, 127}}, {'N', {127, 4, 8, 16, 127}}, {'O', {62, 65, 65, 65, 62}},
            {'P', {127, 9, 9, 9, 6}}, {'Q', {62, 65, 81, 33, 94}}, {'R', {127, 9, 25, 41, 70}}, {'S', {70, 73, 73, 73, 49}}, {'T', {1, 1, 127, 1, 1}},
            {'U', {63, 64, 64, 64, 63}}, {'V', {31, 32, 64, 32, 31}}, {'W', {63, 64, 56, 64, 63}}, {'X', {99, 20, 8, 20, 99}}, {'Y', {7, 8, 112, 8, 7}}, {'Z', {97, 81, 73, 69, 67}},
            {'.', {0, 96, 96, 0, 0}}, {'-', {8, 8, 8, 8, 8}}, {'+', {8, 8, 62, 8, 8}}, {':', {0, 54, 54, 0, 0}}, {'%', {35, 19, 8, 100, 98}}};
        const auto f = font.find(c);
        return f == font.end() ? std::array<std::uint8_t, 5>{} : f->second;
    }
};

class Gif {
public:
    Gif(const std::string& path, int width, int height, const std::array<std::uint32_t, 8>& palette) : out_(path, std::ios::binary) {
        out_ << "GIF89a";
        word(width); word(height);
        byte(0xF2); byte(0); byte(0);                     // one palette of 8 colours for every frame
        for (std::uint32_t c : palette) { byte(c >> 16); byte(c >> 8); byte(c); }
        out_ << "\x21\xFF\x0BNETSCAPE2.0"; byte(3); byte(1); word(0); byte(0);   // repeat for ever
    }
    void frame(const Canvas& c, int hundredths) {
        byte(0x21); byte(0xF9); byte(4); byte(0); word(hundredths); byte(0); byte(0);
        byte(0x2C); word(0); word(0); word(c.width); word(c.height); byte(0);
        compress(c.pixels);
    }
    ~Gif() { byte(0x3B); }

private:
    std::ofstream out_;
    void byte(std::uint32_t b) { out_.put((char)(b & 255)); }
    void word(int w) { byte((std::uint32_t)w); byte((std::uint32_t)w >> 8); }

    // LZW: replace every sequence of pixels that was seen before by its number in a growing dictionary.
    void compress(const std::vector<std::uint8_t>& pixels) {
        constexpr int kBits = 3, kClear = 1 << kBits, kEnd = kClear + 1;
        byte(kBits);
        std::vector<std::uint8_t> bytes;
        std::uint32_t buffer = 0;
        int filled = 0, size = kBits + 1, next = kEnd + 1;
        const auto emit = [&](int code) {
            buffer |= (std::uint32_t)code << filled; filled += size;
            for (; filled >= 8; filled -= 8, buffer >>= 8) bytes.push_back((std::uint8_t)buffer);
        };
        std::vector<std::array<int, 8>> longer(4097);     // longer[code][pixel] = number of the sequence with one more pixel
        const auto reset = [&] { for (auto& row : longer) row.fill(-1); size = kBits + 1; next = kEnd + 1; };
        reset();
        emit(kClear);
        int current = pixels[0];
        for (std::size_t i = 1; i < pixels.size(); ++i) {
            int& found = longer[(std::size_t)current][pixels[i]];
            if (found >= 0) { current = found; continue; }
            emit(current);
            if (next == 4096) { emit(kClear); reset(); }
            else { found = next; if (next == 1 << size) ++size; ++next; }
            current = pixels[i];
        }
        emit(current); emit(kEnd);
        if (filled) bytes.push_back((std::uint8_t)buffer);
        for (std::size_t i = 0; i < bytes.size(); i += 255) {
            const std::size_t n = std::min<std::size_t>(255, bytes.size() - i);
            byte((std::uint32_t)n);
            out_.write((const char*)&bytes[i], (std::streamsize)n);
        }
        byte(0);
    }
};
