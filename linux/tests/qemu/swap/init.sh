#!/bin/sh
# SPDX-License-Identifier: MIT
# init of the swap file's guest test (swap_guest.py). "phase=" on the kernel's
# command line: "all", "cut" (memory on the card, then the power goes) or
# "after" (the start after that). A line "PASS ..." or "FAIL ..." for each check.
export PATH=/usr/bin:/usr/sbin:/bin:/sbin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev 2>/dev/null
mount -t tmpfs run /run
mount -t tmpfs tmp /tmp
mount -t tmpfs storage /storage
mount -t cgroup2 cgroup /sys/fs/cgroup
mkdir -p /run/w /run/v /run/slot /storage/games
mount --make-rshared /
D=/storage/games
O=dirsync,noatime,nodev,nosuid,noexec,uid=1000,gid=1002,fmask=0002,dmask=0002
SWAP=/usr/libexec/thimsy/swap
AGES=0,0,0,0,0,10
dmesg -n 1

phase=all
for w in $(cat /proc/cmdline); do case $w in phase=*) phase=${w#phase=} ;; esac; done

ok() { echo "PASS $1"; }
bad() { echo "FAIL $1: $2"; }
is() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "'$2', not '$3'"; fi; }
yes() { _n=$1; shift; if "$@" > /tmp/out 2>&1; then ok "$_n"; else bad "$_n" "$(cat /tmp/out)"; fi; }
no() { _n=$1; shift; if "$@" > /tmp/out 2>&1; then bad "$_n" "$(cat /tmp/out)"; else ok "$_n"; fi; }
said=
swap() {
	said=$($SWAP "$@" 2>&1)
	echo "     swap $1: $said"
}
field() { # NAME: from what swap said last
	_v=${said#* "$1"=}
	echo "${_v%% *}"
}
free_mb() { df -m $D | awk 'NR==2 {print $4}'; }
wait_for() { # FILE SECONDS
	_i=0
	while [ ! -e "$1" ] && [ $_i -lt $(($2 * 5)) ]; do sleep 0.2; _i=$((_i + 1)); done
	[ -e "$1" ]
}
# below: the drive without its covers, where root alone can look
below() { mkdir -p /run/below && mount --bind $D /run/below && mount --make-private /run/below; }
above() { umount /run/below; }
# until COUNT bytes are on the card, or six runs
until_used() {
	_i=0
	while [ $_i -lt "${2:-6}" ]; do
		swap write 4000000000 4000000000 $AGES
		[ "$(field used)" -ge "$1" ] && return 0
		_i=$((_i + 1))
	done
	return 1
}
finish() {
	echo "GUEST-DONE"
	sync
	poweroff -f
}
trap 'echo "FAIL init: it ended early"; finish' EXIT

grep -E "MemTotal|MemAvailable" /proc/meminfo
[ $phase = after ] || yes "a new exFAT drive" mkfs.exfat -L GAMES /dev/vda
[ $phase = after ] && { fsck.exfat -n /dev/vda; echo "     fsck after the power cut: $?"; fsck.exfat -y /dev/vda > /dev/null; }
yes "it is mounted as the session mounts it" mount -t exfat -o $O /dev/vda $D

if [ $phase = after ]; then
	below
	echo "     left on the card: $(ls -la /run/below/.thimsy-swap | grep pages)"
	yes "the power cut left the file" test -f /run/below/.thimsy-swap/pages
	above
	swap start
	swap place $D
	is "the start after it" "${said%% *}" ok
	below
	no "deletes the file" test -e /run/below/.thimsy-swap/pages
	above
	swap off
	yes "the drive goes" umount $D
	yes "and is clean" fsck.exfat -n /dev/vda
	trap - EXIT
	finish
fi

# ---- Compressed memory alone ----
swap start
is "start" "$(field state) $(field backing) $(field file)" "memory 1 0"
is "the swap header is not kept in the area" "$(field stored)" 0
is "the area is as large as the memory" "$(field size)" "$(($(awk '/^MemTotal/ {print $2}' /proc/meminfo) * 1024))"
is "it is zram that is the swap area" "$(awk 'NR==2 {print $1}' /proc/swaps)" /dev/zram0
echo "     $(cat /sys/block/zram0/comp_algorithm); compressed_writeback $(cat /sys/block/zram0/compressed_writeback); $(cat /sys/block/zram0/backing_dev)"

# ---- The folder and its cover: a launch and a slot from before, and ones that come after ----
is "a slot made before the folder" "$(guest bind $D /run/slot)" ok
guest view $D $D /run/v &
wait_for /run/v/view 20
is "a launch from before the folder" "$(cat /run/v/view)" ok
swap place $D
is "place" "$(field state) $(field file)" "memory 0"
yes "the folder is there and empty for root too" test -z "$(ls -A $D/.thimsy-swap)"
no "and nothing can be made in it" touch $D/.thimsy-swap/x
no "nor through the slot from before" touch /run/slot/.thimsy-swap/x
mkdir -p /run/slot2 /run/v2
is "a slot made after it" "$(guest bind $D /run/slot2)" ok
no "has the cover too" touch /run/slot2/.thimsy-swap/x
guest view $D $D /run/v2 &
wait_for /run/v2/view 20
is "a launch from after it" "$(cat /run/v2/view)" ok
below
is "the folder's attributes" "$(guest attrs /run/below/.thimsy-swap)" "hidden system"

# With a way past the cover no file is made: this mount is one.
mkdir -p /run/w
MB=$(($(awk '/^MemTotal/ {print $2}' /proc/meminfo) / 1024))
guest fill $((MB * 115 / 100)) /run/w &
wait_for /run/w/ready 600 || bad "the memory is filled" "no answer"
echo "     $(grep -E MemAvailable /proc/meminfo) $(cat /sys/block/zram0/mm_stat)"
sleep 11
swap write 4000000000 4000000000 $AGES
case $said in *"without its cover"*) ok "no file while the folder can be reached" ;; *) bad "no file while the folder can be reached" "$said" ;; esac
is "and none was left" "$(ls /run/below/.thimsy-swap)" ""
above

# ---- Onto the card ----
before=$(free_mb)
until_used 67108865 8
yes "old memory goes to the card and the file grows" test "$(field file)" -gt 67108864
file=$(field file) used=$(field used)
yes "the file is never larger than the memory" test $file -le "$(field size)"
yes "it is as large as it says" test $((before - $(free_mb))) -ge $((file / 1048576 - 2))
echo "     bd_stat $(cat /sys/block/zram0/bd_stat); $(cat /sys/block/loop0/loop/backing_file); direct $(cat /sys/block/loop0/loop/dio)"
is "without the page cache" "$(cat /sys/block/loop0/loop/dio)" 1
below
is "the file's attributes" "$(guest attrs /run/below/.thimsy-swap/pages)" "hidden system"
above

# ---- What a game can do ----
none="list=no read=no write=no make=no rename=no delete=no rmdir=no "
for v in /run/v /run/v2; do
	: > $v/go
	wait_for $v/seen 30
	is "a game of a launch ($v)" "$(sed -n 's/^game: //p' $v/seen)" "$none"
	is "with namespaces of its own ($v)" "$(sed -n 's/^inside: //p' $v/seen)" "umount=no detach=no bind-without=no $none"
done
is "Nano's user" "$(guest try $D/.thimsy-swap 1000)" "$none"
is "a computer through a slot from before" "$(guest try /run/slot/.thimsy-swap 1000)" "$none"
is "a computer through a slot from after" "$(guest try /run/slot2/.thimsy-swap 1000)" "$none"
is "where the file is" "$(find $D /run/slot /run/slot2 -name pages)" ""

# ---- It is read back right, while other files come and go beside it ----
( i=0; while [ $i -lt 40 ]; do dd if=/dev/urandom of=$D/f$i bs=1M count=3 2>/dev/null; [ $((i % 3)) = 0 ] || rm -f $D/f$((i - 1)); i=$((i + 1)); done; : > /run/w/churned ) &
rm -f /run/w/checked; : > /run/w/check
wait_for /run/w/checked 900
is "everything reads back as it was" "$(cat /run/w/checked)" good
wait_for /run/w/churned 300
sleep 11
until_used 1 3
rm -f /run/w/checked; : > /run/w/check
wait_for /run/w/checked 900
is "and again after more writing" "$(cat /run/w/checked)" good

# ---- Smaller, and gone ----
sleep 11
until_used 67108865 8
file=$(field file)
: > /run/w/half
wait_for /run/w/halved 100
swap trim
echo "     file $file, now $(field file), in use $(field used)"
yes "the file shrinks when memory is given back" test "$(field file)" -lt $file
rm -f /run/w/checked; : > /run/w/check
wait_for /run/w/checked 900
is "what is left reads back" "$(cat /run/w/checked)" good
swap fold
is "at rest all of it comes back" "$(field state) $(field file) $(field used)" "memory 0 0"
below
is "and the file is gone" "$(ls -A /run/below/.thimsy-swap)" ""
above
rm -f /run/w/checked; : > /run/w/check
wait_for /run/w/checked 900
is "with nothing lost" "$(cat /run/w/checked)" good

# ---- Letting the drive go, with a launch and slots on it ----
sleep 11
until_used 1 6
swap release
is "release" "$(field state) $(field file)" "memory 0"
no "the folder is gone" test -e $D/.thimsy-swap
: > /run/v/end; : > /run/v2/end; sleep 1
umount /run/slot && umount /run/slot2
yes "and the drive can be taken out" umount $D
yes "clean" fsck.exfat -n /dev/vda

# ---- A nearly full drive in pieces ----
mount -t exfat -o $O /dev/vda $D
total=$(df -m $D | awk 'NR==2 {print $2}')
reserve=$((total / 20)); [ $reserve -gt 1024 ] || reserve=1024
i=0
while [ "$(free_mb)" -gt $((reserve - 60)) ]; do dd if=/dev/zero of=$D/p$i bs=1M count=20 2>/dev/null; i=$((i + 1)); done
j=1
while [ "$(free_mb)" -lt $((reserve + 90)) ]; do rm -f $D/p$j; j=$((j + 2)); done
echo "     $(free_mb) MB free of $total, $reserve MB are the user's"
swap place $D
until_used 1 4
echo "     $(free_mb) MB free"
yes "the user's part stays free" test "$(free_mb)" -ge $reserve
yes "and the rest is used, in pieces" test "$(field file)" -gt 0
dd if=/dev/zero of=$D/more bs=1M count=60 2>/dev/null
swap write 4000000000 4000000000 $AGES
case $said in *"nearly full"*) ok "a drive that fills up is not written to" ;; *) bad "a drive that fills up is not written to" "$said" ;; esac
rm -f /run/w/checked; : > /run/w/check
wait_for /run/w/checked 900
is "read back from the pieces" "$(cat /run/w/checked)" good

if [ $phase = cut ]; then
	sleep 11
	rm -f $D/p*
	until_used 100000000 8
	sync
	trap - EXIT
	echo "GUEST-CUT"
	sleep 100000
fi

# ---- The end, with memory on the card ----
sleep 11
rm -f $D/p* $D/more
until_used 30000000 6
: > /run/w/end; sleep 1
swap off
is "off" "$(field state)" off
is "no swap area is left" "$(wc -l < /proc/swaps)" 1
no "no folder is left" test -e $D/.thimsy-swap
yes "the drive goes" umount $D
yes "clean again" fsck.exfat -n /dev/vda

# ---- A processor without the AES instructions ----
sed 's/ aes / /' /proc/cpuinfo > /run/cpuinfo && mount --bind /run/cpuinfo /proc/cpuinfo
yes "this processor has them" sh -c "umount /proc/cpuinfo; grep -q ' aes ' /proc/cpuinfo; r=\$?; mount --bind /run/cpuinfo /proc/cpuinfo; exit \$r"
mount -t exfat -o $O /dev/vda $D
swap start
is "Adiantum instead" "$(field backing)" 1
swap place $D
grep -A3 adiantum /proc/crypto | head -4
rm -rf /run/w; mkdir /run/w
guest fill $((MB * 115 / 100)) /run/w &
wait_for /run/w/ready 600
sleep 11
until_used 1 6
yes "it writes" test "$(field used)" -gt 0
rm -f /run/w/checked; : > /run/w/check
wait_for /run/w/checked 900
is "and reads back" "$(cat /run/w/checked)" good
: > /run/w/end; sleep 1
swap off
yes "the drive goes at the end" umount $D
trap - EXIT
finish
