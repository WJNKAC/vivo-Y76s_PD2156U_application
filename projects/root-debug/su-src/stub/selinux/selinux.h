#ifndef _STUB_SELINUX_H
#define _STUB_SELINUX_H
int setfilecon(const char *path, const char *context);
int setexeccon(const char *context);
int setfscreatecon(const char *context);
#endif
