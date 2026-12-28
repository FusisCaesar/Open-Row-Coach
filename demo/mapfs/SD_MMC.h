#pragma once
// A read-only "SD card" for src/map_data.cpp alone: /map/*.rmap come from the files the build bundles into
// the WebAssembly file system. Every other module still hits shim/SD_MMC.h and fails to build, so nothing
// else can start reading or writing a card by accident. The Makefile puts this folder first on the include
// path for map_data.cpp only.
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <string>

class File {
public:
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    File(File&& o) noexcept { take(o); }
    File& operator=(File&& o) noexcept {
        if (this != &o) {
            close();
            take(o);
        }
        return *this;
    }
    ~File() { close(); }

    explicit operator bool() const { return file_ || dir_; }
    size_t read(uint8_t* buf, size_t n) { return file_ ? fread(buf, 1, n, file_) : 0; }
    bool seek(uint32_t) { return false; }
    size_t write(const uint8_t*, size_t) { return 0; }
    size_t size() const { return size_; }
    const char* name() const { return name_.c_str(); }
    void close() {
        if (file_) fclose(file_);
        if (dir_) closedir(dir_);
        file_ = nullptr;
        dir_ = nullptr;
    }

    File openNextFile() {
        File out;
        while (dir_) {
            dirent* e = readdir(dir_);
            if (!e) break;
            if (e->d_name[0] == '.') continue;
            std::string path = path_ + "/" + e->d_name;
            if (out.openFile(path.c_str(), e->d_name)) break;
        }
        return out;
    }

private:
    friend class SdCard;
    FILE* file_ = nullptr;
    DIR* dir_ = nullptr;
    size_t size_ = 0;
    std::string name_, path_;

    void take(File& o) {
        file_ = o.file_;
        dir_ = o.dir_;
        size_ = o.size_;
        name_ = o.name_;
        path_ = o.path_;
        o.file_ = nullptr;
        o.dir_ = nullptr;
    }
    bool openFile(const char* path, const char* name) {
        struct stat st;
        if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) return false;
        file_ = fopen(path, "rb");
        if (!file_) return false;
        size_ = (size_t)st.st_size;
        name_ = name;
        return true;
    }
};

class SdCard {
public:
    File open(const char* path, const char* mode = "r") {
        File f;
        if (mode[0] != 'r' || mode[1] == '+') return f;  // nothing is written in the demo
        struct stat st;
        if (stat(path, &st) != 0) return f;
        if (S_ISDIR(st.st_mode)) {
            f.dir_ = opendir(path);
            f.path_ = path;
        } else {
            f.openFile(path, path);
        }
        return f;
    }
    bool remove(const char*) { return false; }
};

inline SdCard SD_MMC;
