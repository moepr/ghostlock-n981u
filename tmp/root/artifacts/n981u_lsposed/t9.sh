#!/system/bin/sh
dd if=/data/local/tmp/gl/policy_mod30.bin of=/sys/fs/selinux/load bs=2000000 count=1
echo load_rc=$?
cat /sys/fs/selinux/enforce
