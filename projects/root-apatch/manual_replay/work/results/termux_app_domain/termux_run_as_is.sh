#!/system/bin/sh
exec > "$HOME/termux_chain.log" 2>&1
echo "run_start ctx=$(cat /proc/self/attr/current) id=$(id)"
cd "$HOME/replay_sd_pack" || exit 1
sh pack/run_chain.sh < /dev/null
echo "CHAIN_RC=$?"
