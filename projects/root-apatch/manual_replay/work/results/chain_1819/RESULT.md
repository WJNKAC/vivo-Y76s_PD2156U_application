# 2026-12-24 18:19 刷新 KO 后完整链通过；酷安仍崩溃

- 反复的 **KO md5 不一致**：18:10 设备 pack/late/kernelpatch.ko=`efefff...`，host=`ca332f...`，
  late-load no-lkm；18:19 `clean_push` 重新推 host `ca332f...` 并校验通过。
- 然后完整 v5.80 链：`CHAIN-RESULT=OK`、`LATE-LOAD/SU/MODULE/APD=OK`；**设备侧 KO 保持 ca332**，
  说明 APatch 本次未改写 KO；18:10 的 `efeff` 来源仍未锁定（需要查谁在之前写入了不同 KO）。
- **O3 本次通过**（`FINM STABLET ok` 后未再出现 configfs_read_file 空指针）；18:03 的 O3 失败是间歇性的，
  仍按 `work/results/chain_1803/` 的 O3/private_data 逻辑缺口处理。
- 完整链后打开酷安：**仍稳定崩溃**（本次 2 个进程），AVC `app=com.coolapk.market open /dev/ashmem`；
  root-only 5/5 正常、full chain 稳定失败。说明 **APatch 完整链** 下 app 路径问题可稳定复现，
  但 policy diff 无 app 变化；仍需定位 APatch LKM runtime/ashmem 路径。
