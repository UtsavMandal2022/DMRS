#pragma once
// Read-only memory map of an input file. The parser runs directly over the
// mapping, so a multi-gigabyte ITCH day is never copied into user space.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace tr {

class MappedFile {
public:
    explicit MappedFile(const std::string& path) {
        fd_ = ::open(path.c_str(), O_RDONLY);
        if (fd_ < 0) throw std::runtime_error("cannot open " + path);
        struct stat st {};
        if (::fstat(fd_, &st) != 0) throw std::runtime_error("cannot stat " + path);
        size_ = size_t(st.st_size);
        if (size_ == 0) return;
        void* m = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (m == MAP_FAILED) throw std::runtime_error("cannot mmap " + path);
        data_ = static_cast<const uint8_t*>(m);
        ::madvise(m, size_, MADV_SEQUENTIAL);
    }
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    ~MappedFile() {
        if (data_) ::munmap(const_cast<uint8_t*>(data_), size_);
        if (fd_ >= 0) ::close(fd_);
    }
    // Touch every page so benchmarks measure parsing, not page faults.
    void prefault() const {
        volatile uint8_t sink = 0;
        for (size_t i = 0; i < size_; i += 4096) sink = sink + data_[i];
        (void)sink;
    }
    const uint8_t* data() const { return data_; }
    size_t size() const { return size_; }

private:
    int fd_ = -1;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

}  // namespace tr
