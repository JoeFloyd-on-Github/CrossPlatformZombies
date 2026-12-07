#pragma once
// Portable replacement for MFC's CArchive: the same IsStoring()/operator<</operator>> interface over a
// binary file. Values are written in the machine's native layout, which is little-endian on every
// platform we target (x86-64, ARM64). Strings are a uint32 byte count followed by UTF-8 bytes.
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

class SimArchive {
public:
    enum Mode { Load, Store };

    SimArchive(const std::string& path, Mode mode)
        : m_Mode(mode),
          m_File(path, std::ios::binary | (mode == Store ? std::ios::out | std::ios::trunc : std::ios::in)) {
        if (!m_File) throw std::runtime_error("Cannot open " + path);
    }

    bool IsStoring() const { return m_Mode == Store; }
    bool IsLoading() const { return m_Mode == Load; }
    // True when every byte of the file has been read (used to detect optional trailing sections).
    bool AtEnd() { return m_File.peek() == std::char_traits<char>::eof(); }

    template <typename T, std::enable_if_t<std::is_arithmetic_v<T> || std::is_enum_v<T>, int> = 0>
    SimArchive& operator<<(const T& v) { Write(&v, sizeof(T)); return *this; }

    template <typename T, std::enable_if_t<std::is_arithmetic_v<T> || std::is_enum_v<T>, int> = 0>
    SimArchive& operator>>(T& v) { Read(&v, sizeof(T)); return *this; }

    SimArchive& operator<<(const std::string& s) {
        std::uint32_t n = (std::uint32_t)s.size();
        Write(&n, sizeof n);
        Write(s.data(), n);
        return *this;
    }
    SimArchive& operator>>(std::string& s) {
        std::uint32_t n = 0;
        Read(&n, sizeof n);
        if (n > (1u << 28)) throw std::runtime_error("Corrupt save file (string length)");
        s.resize(n);
        Read(s.data(), n);
        return *this;
    }

    // Bulk I/O of trivially copyable element arrays (a uint64 count, then the raw elements).
    template <typename T> void WriteArray(const std::vector<T>& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        std::uint64_t n = v.size(); Write(&n, sizeof n);
        if (n) Write(v.data(), n * sizeof(T));
    }
    template <typename T> void ReadArray(std::vector<T>& v, std::uint64_t maxCount = (1ull << 32)) {
        static_assert(std::is_trivially_copyable_v<T>);
        std::uint64_t n = 0; Read(&n, sizeof n);
        if (n > maxCount) throw std::runtime_error("Corrupt file (array length)");
        v.resize((size_t)n);
        if (n) Read(v.data(), n * sizeof(T));
    }

private:
    void Write(const void* p, std::size_t n) {
        m_File.write(static_cast<const char*>(p), (std::streamsize)n);
        if (!m_File) throw std::runtime_error("Write failed");
    }
    void Read(void* p, std::size_t n) {
        m_File.read(static_cast<char*>(p), (std::streamsize)n);
        if (!m_File) throw std::runtime_error("Unexpected end of save file");
    }

    Mode m_Mode;
    std::fstream m_File;
};
