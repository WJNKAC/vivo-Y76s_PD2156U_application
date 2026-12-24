#include <jni.h>
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/ashmem.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/xattr.h>
#include <unistd.h>

#define TAG "ASHMEMPROBE"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

static void log_label(const char *path) {
    char buf[256];
    memset(buf, 0, sizeof(buf));
    ssize_t n = lgetxattr(path, "security.selinux", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = 0;
        LOGI("NODE label path=%s label=%s", path, buf);
    } else {
        LOGI("NODE label path=%s errno=%d", path, errno);
    }
}

static void probe_one(const char *path) {
    struct stat st;
    errno = 0;
    int sr = lstat(path, &st);
    LOGI("NODE stat path=%s r=%d errno=%d mode=%o major=%u minor=%u",
         path, sr, errno, sr == 0 ? (unsigned)(st.st_mode & 07777) : 0,
         sr == 0 ? (unsigned)major(st.st_rdev) : 0,
         sr == 0 ? (unsigned)minor(st.st_rdev) : 0);
    log_label(path);
    if (sr != 0) return;
    errno = 0;
    int fd = open(path, O_RDWR | O_CLOEXEC);
    int e = errno;
    LOGI("NODE open path=%s fd=%d errno=%d", path, fd, e);
    if (fd < 0) return;
    errno = 0;
    int ir = ioctl(fd, ASHMEM_SET_NAME, "ashmemprobe");
    LOGI("NODE ioctl_name path=%s r=%d errno=%d", path, ir, errno);
    errno = 0;
    size_t sz = 4096;
    ir = ioctl(fd, ASHMEM_SET_SIZE, sz);
    LOGI("NODE ioctl_size path=%s r=%d errno=%d", path, ir, errno);
    errno = 0;
    void *m = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    int me = errno;
    LOGI("NODE mmap path=%s r=%p errno=%d", path, m, me);
    if (m != MAP_FAILED) munmap(m, sz);
    close(fd);
}

JNIEXPORT void JNICALL
Java_com_example_ashmemprobe_Probe_nativeProbeNodes(JNIEnv *env, jclass cls) {
    (void)env;
    (void)cls;
    LOGI("NATIVE_NODES begin");
    DIR *d = opendir("/dev");
    if (!d) {
        LOGI("NATIVE_NODES opendir /dev errno=%d", errno);
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "ashmem", 6) == 0) {
            char path[512];
            snprintf(path, sizeof(path), "/dev/%s", de->d_name);
            probe_one(path);
        }
    }
    closedir(d);
    LOGI("NATIVE_NODES end");
}

JNIEXPORT void JNICALL
Java_com_example_ashmemprobe_Probe_nativeProbePath(JNIEnv *env, jclass cls, jstring jpath) {
    (void)cls;
    if (!jpath) return;
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    if (!path) return;
    LOGI("NATIVE_PATH begin path=%s", path);
    probe_one(path);
    LOGI("NATIVE_PATH end path=%s", path);
    (*env)->ReleaseStringUTFChars(env, jpath, path);
}

JNIEXPORT void JNICALL
Java_com_example_ashmemprobe_Probe_nativeProbeLibcutils(JNIEnv *env, jclass cls) {
    (void)env;
    (void)cls;
    LOGI("NATIVE_LIBCUTILS begin");
    const char *libs[] = {
        "/apex/com.android.vndk.v30/lib64/libcutils.so",
        "/system/lib64/libcutils.so",
        "libcutils.so",
        NULL
    };
    void *h = NULL;
    for (int i = 0; libs[i]; i++) {
        errno = 0;
        h = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
        LOGI("NATIVE_LIBCUTILS dlopen path=%s h=%p errno=%d", libs[i], h, errno);
        if (h) break;
    }
    if (!h) {
        LOGI("NATIVE_LIBCUTILS dlopen fail: %s", dlerror());
        return;
    }
    void *sym = dlsym(h, "ashmem_create_region");
    if (!sym) {
        LOGI("NATIVE_LIBCUTILS dlsym ashmem_create_region fail: %s", dlerror());
        dlclose(h);
        return;
    }
    int (*fn)(const char *, size_t) = (int (*)(const char *, size_t))sym;
    errno = 0;
    int fd = fn("ashmemprobe-libcutils", 4096);
    LOGI("NATIVE_LIBCUTILS ashmem_create_region fd=%d errno=%d", fd, errno);
    if (fd >= 0) close(fd);
    dlclose(h);
    LOGI("NATIVE_LIBCUTILS end");
}
