#ifndef _STUB_CUTILS_MULTIUSER_H
#define _STUB_CUTILS_MULTIUSER_H
static inline int multiuser_get_user_id(int uid) { return uid / 100000 - 1; }
#endif
