/* v3.26: 跨编译单元 trampoline —— 防止 -O2 把热路径上的 stamp 调用折叠掉 */
void ks_tramp(void (*fn)(void)) { if (fn) fn(); }
