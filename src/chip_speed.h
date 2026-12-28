/* Asks the driver of an Adreno graphics chip for its full speed (on), or for the speed the phone chooses (off), which is the usual
 * state. The limits of the phone for heat stay. The way of adrenotools (Billy Laws, BSD-2-Clause: adrenotools_set_turbo); the
 * structure is KGSL's ioctl ABI (msm_kgsl.h). It holds for the whole phone until it is taken back, so run-bionic.sh takes it back
 * before and behind every game. Returns 0 or errno. */
#pragma once
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/ioctl.h>
#include <unistd.h>
static inline int gow3_chip_full_speed(int on) {
    struct { unsigned int type; void *value; size_t sizebytes; } property;
    unsigned int chooses = on ? 0u : 1u;
    property.type = 0xE; /* KGSL_PROP_PWRCTRL */
    property.value = &chooses;
    property.sizebytes = sizeof(chooses);
    const int file = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (file < 0) return errno ? errno : 1;
    const int result = ioctl(file, _IOW(0x09, 0x32, property), &property) == 0 ? 0 : errno ? errno : 1;
    close(file);
    return result;
}
#else
static inline int gow3_chip_full_speed(int on) { (void)on; return ENOSYS; }
#endif
