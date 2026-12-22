# 稳定矩阵结果（2026年 12月 22日 星期二 20:18:59 CST）
基线: ghostlock_v5.60 (KS_ADD_ION=1, KS_REBUILD2=1, KS_UNLINKF=1->fake-guard, KS_WRITETEST=1)
## A1 (2026年 12月 22日 星期二 20:21:06 CST)
```
chain_ok=1 attempts=1
[chain] su_ns id: uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log),1011(adb),1015(sdcard_rw),1028(sdcard_r),3001(net_bt_admin),3002(net_bt),3003(inet),3006(net_bw_stats),3009(readproc),3011(uhid) context=u:r:shell:s0
CHAIN-RESULT=OK daemon=8955 shx=8985 su_ns=ok log=/data/local/tmp/replay/selc_202018.log
[chain] trace=/data/local/tmp/replay/trace_202018.txt
uptime=98.21
enforce=Permissive
misc_count=41
misc_ashmem=1
misc_ion=1
misc_mali=1
termux_top=0
termux_resumed=1
termux_sig=0
render_crash=0
ion_enodev=0
settings_top=1
settings_resumed=1
settings_sig=0
ss=2
services=246
daemon=8955
shx=8985
shxid=uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log)
shxrc=7
fd_daemon=236
logcat_fatal=0
dmesg_tail=[  111.846093] (1)[461:logd.reader]logd: logdr: UID=2000 GID=2000 PID=9429 n tail=0 logMask=99 pid=0
---- trace ----
== trace 202018 Tue Dec 22 20:20:51 CST 2026
slide=0x7a7400000
FINM mlsave3 r=8/8 next=0xffffff8027b03c98 prev=0xffffffc430f39e18
FINM UNLINKF fakechk name=0xffffff87b0ce4c74 fops=0xffffff87b10a34d0 isFake=0
FINM UNLINKF SKIP (not fake, keep node)
FINM ION-PTR r=8 p=0xffffffc430f39e00
FINM ION-PTR minor=127 r=8 namep=0xffffff87b0ce4c74(r=8) fops=0xffffff87b10a34d0(r=8) node=0xffffffc430f39e18
FINM ION-ADD node=0xffffffc430f39e18
FINM LINKCHK nodes=30 dup=0
FINM REBUILD2 nodes=41 ok=41 lastw=8/8
FINM REBUILD2 rb head.next=0xffffff87b1a10c90 head.prev=0xffffff87aa599aa8
FINM LINKCHK walked=41 closed=1
FINM WTEST addr=0xffffff87b2658428 r0=8 v0=0xffffffc430f39e00 w=8 r1=8 v1=0xffffffc430f39e00 eq=1
-- proc/misc
239 uhid
107 ashmem
223 uinput
183 hw_random
237 loop-control
200 tun
229 fuse
236 device-mapper
115 RT_Monitor
 95 mtp_usb
106 alarm
103 smartpa
101 vivo_audio_ktv_dev
119 vivo_sensorhub
114 mdp_sync
111 handshake_accessory
108 misc-sd
102 usip
125 gz_kree
124 atf_log
123 atf_raw_buf
117 aed0
116 aed1
110 filedelete
121 mcupm
118 scp
122 sspm
112 gbe
113 cpu_loading
127 ion
126 mmp
120 mali0
109 nq-nci
105 log_drop
104 log_common
100 cpu_dma_latency
 99 network_latency
 98 network_throughput
 97 memory_bandwidth
 96 usb_accessory
-- enforce=Permissive uptime=98.12
```
## A2 (2026年 12月 22日 星期二 20:23:12 CST)
```
chain_ok=1 attempts=1
[chain] su_ns id: uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log),1011(adb),1015(sdcard_rw),1028(sdcard_r),3001(net_bt_admin),3002(net_bt),3003(inet),3006(net_bw_stats),3009(readproc),3011(uhid) context=u:r:shell:s0
CHAIN-RESULT=OK daemon=8943 shx=8969 su_ns=ok log=/data/local/tmp/replay/selc_202223.log
[chain] trace=/data/local/tmp/replay/trace_202223.txt
uptime=96.56
enforce=Permissive
misc_count=41
misc_ashmem=1
misc_ion=1
misc_mali=1
termux_top=0
termux_resumed=1
termux_sig=0
render_crash=0
ion_enodev=0
settings_top=1
settings_resumed=1
settings_sig=0
ss=2
services=246
daemon=8943
shx=8969
shxid=uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log)
shxrc=7
fd_daemon=242
logcat_fatal=0
dmesg_tail=[  110.347821] (3)[461:logd.reader]logd: logdr: UID=2000 GID=2000 PID=9433 n tail=0 logMask=99 pid=0
---- trace ----
== trace 202223 Tue Dec 22 20:22:57 CST 2026
slide=0x1cf2600000
FINM mlsave3 r=8/8 next=0xffffff802650bc98 prev=0xffffffebb0fb5218
FINM UNLINKF fakechk name=0xffffff9cfbee4c74 fops=0xffffff9cfc2a34d0 isFake=0
FINM UNLINKF SKIP (not fake, keep node)
FINM ION-PTR r=8 p=0xffffffebb0fb5200
FINM ION-PTR minor=127 r=8 namep=0xffffff9cfbee4c74(r=8) fops=0xffffff9cfc2a34d0(r=8) node=0xffffffebb0fb5218
FINM ION-ADD node=0xffffffebb0fb5218
FINM LINKCHK nodes=30 dup=0
FINM REBUILD2 nodes=41 ok=41 lastw=8/8
FINM REBUILD2 rb head.next=0xffffff9cfcc10c90 head.prev=0xffffff9cf9be4aa8
FINM LINKCHK walked=41 closed=1
FINM WTEST addr=0xffffff9cfd858428 r0=8 v0=0xffffffebb0fb5200 w=8 r1=8 v1=0xffffffebb0fb5200 eq=1
-- proc/misc
239 uhid
107 ashmem
223 uinput
183 hw_random
237 loop-control
200 tun
229 fuse
236 device-mapper
115 RT_Monitor
 95 mtp_usb
106 alarm
103 smartpa
101 vivo_audio_ktv_dev
119 vivo_sensorhub
114 mdp_sync
111 handshake_accessory
108 misc-sd
102 usip
125 gz_kree
124 atf_log
123 atf_raw_buf
117 aed0
116 aed1
110 filedelete
121 mcupm
118 scp
122 sspm
112 gbe
113 cpu_loading
127 ion
126 mmp
120 mali0
109 nq-nci
105 log_drop
104 log_common
100 cpu_dma_latency
 99 network_latency
 98 network_throughput
 97 memory_bandwidth
 96 usb_accessory
-- enforce=Permissive uptime=96.48
```
## A3 (2026年 12月 22日 星期二 20:25:19 CST)
```
chain_ok=1 attempts=1
[chain] su_ns id: uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log),1011(adb),1015(sdcard_rw),1028(sdcard_r),3001(net_bt_admin),3002(net_bt),3003(inet),3006(net_bw_stats),3009(readproc),3011(uhid) context=u:r:shell:s0
CHAIN-RESULT=OK daemon=8912 shx=8941 su_ns=ok log=/data/local/tmp/replay/selc_202430.log
[chain] trace=/data/local/tmp/replay/trace_202430.txt
uptime=97.33
enforce=Permissive
misc_count=41
misc_ashmem=1
misc_ion=1
misc_mali=1
termux_top=0
termux_resumed=1
termux_sig=0
render_crash=0
ion_enodev=0
settings_top=1
settings_resumed=1
settings_sig=0
ss=2
services=246
daemon=8912
shx=8941
shxid=uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log)
shxrc=7
fd_daemon=239
logcat_fatal=0
dmesg_tail=[  110.821549] (0)[366:kworker/0:2]vchg_reserved_block:: vchg_reserved_rw: Read,val=0x131 --> 0x131(
---- trace ----
== trace 202430 Tue Dec 22 20:25:05 CST 2026
slide=0x1c96a00000
FINM mlsave3 r=8/8 next=0xffffff8028903c98 prev=0xffffffc430f04a18
FINM UNLINKF fakechk name=0xffffff9ca02e4c74 fops=0xffffff9ca06a34d0 isFake=0
FINM UNLINKF SKIP (not fake, keep node)
FINM ION-PTR r=8 p=0xffffffc430f04a00
FINM ION-PTR minor=127 r=8 namep=0xffffff9ca02e4c74(r=8) fops=0xffffff9ca06a34d0(r=8) node=0xffffffc430f04a18
FINM ION-ADD node=0xffffffc430f04a18
FINM LINKCHK nodes=30 dup=0
FINM REBUILD2 nodes=41 ok=41 lastw=8/8
FINM REBUILD2 rb head.next=0xffffff9ca1010c90 head.prev=0xffffff9c9a7afaa8
FINM LINKCHK walked=41 closed=1
FINM WTEST addr=0xffffff9ca1c58428 r0=8 v0=0xffffffc430f04a00 w=8 r1=8 v1=0xffffffc430f04a00 eq=1
-- proc/misc
239 uhid
107 ashmem
223 uinput
183 hw_random
237 loop-control
200 tun
229 fuse
236 device-mapper
115 RT_Monitor
 95 mtp_usb
106 alarm
103 smartpa
101 vivo_audio_ktv_dev
119 vivo_sensorhub
114 mdp_sync
111 handshake_accessory
108 misc-sd
102 usip
125 gz_kree
124 atf_log
123 atf_raw_buf
117 aed0
116 aed1
110 filedelete
121 mcupm
118 scp
122 sspm
112 gbe
113 cpu_loading
127 ion
126 mmp
120 mali0
109 nq-nci
105 log_drop
104 log_common
100 cpu_dma_latency
 99 network_latency
 98 network_throughput
 97 memory_bandwidth
 96 usb_accessory
-- enforce=Permissive uptime=97.26
```
## B1-reboot (2026年 12月 22日 星期二 20:26:06 CST)
```
boot=1
uptime=30.61
enforce=Enforcing
ss=2
svc=245
crash=0
```
## B2-reboot (2026年 12月 22日 星期二 20:26:47 CST)
```
boot=1
uptime=27.13
enforce=Enforcing
ss=2
svc=245
crash=0
```
