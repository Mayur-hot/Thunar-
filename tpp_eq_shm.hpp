#pragma once
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

static constexpr uint32_t TPP_EQ_SHM_MAGIC = 0x54504551u;

struct EqShm {
    uint32_t magic; uint32_t gen; float pre; float bands[10];
    float gain_l; float gain_r;
    uint32_t dsp_gen; uint8_t eq_on; uint8_t vdc_on; uint8_t irs_on; uint8_t denoise_on; uint8_t mono_on;
    uint8_t swap_lr; uint8_t mute_l; uint8_t mute_r;
    char vdc_path[512]; char irs_path[512];
};

inline EqShm* tpp_open_eq_shm(bool rw) {
    char path[96]; std::snprintf(path, sizeof(path), "/dev/shm/tpp_eq_%u.bin", static_cast<unsigned>(getuid()));
    int fd = open(path, rw ? (O_CREAT | O_RDWR | O_CLOEXEC) : (O_RDONLY | O_CLOEXEC), 0600);
    if (fd < 0) return nullptr;
    if (rw && ftruncate(fd, sizeof(EqShm)) != 0) { close(fd); return nullptr; }
    void* p = mmap(nullptr, sizeof(EqShm), rw ? (PROT_READ | PROT_WRITE) : PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return (p == MAP_FAILED) ? nullptr : static_cast<EqShm*>(p);
}
