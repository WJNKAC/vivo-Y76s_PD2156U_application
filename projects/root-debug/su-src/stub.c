#include "selinux/selinux.h"
int setfilecon(const char *path, const char *context) { (void)path; (void)context; return 0; }
int setexeccon(const char *context) { (void)context; return 0; }
int setfscreatecon(const char *context) { (void)context; return 0; }
