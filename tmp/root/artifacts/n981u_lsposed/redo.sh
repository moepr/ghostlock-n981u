#!/system/bin/sh
V=/data/local/tmp/gl/v32
BIN=/data/adb/magisk
TMP=/debug_ramdisk
LOG=/data/local/tmp/gl/v32_redo.log
exec >> $LOG 2>&1
echo "=== v32 redo $(date)"
mount -t tmpfs -o mode=0755 tmpfs $TMP
mount --bind /data/local/tmp/gl/v31/busybox2 /system/bin/sgdisk
ln -sf /system/bin/sgdisk $BIN/busybox
cp -f $V/magisk $TMP/magisk
cp -f $V/magiskpolicy $TMP/magiskpolicy
chmod 755 $TMP/magisk $TMP/magiskpolicy
mkdir -p $TMP/.magisk/device $TMP/.magisk/worker
mknod $TMP/.magisk/device/preinit b 1 1 2>/dev/null
touch $TMP/.magisk/config $TMP/.magisk/live
export MAGISKTMP=$TMP
mount --bind $V/magiskpolicy /system/bin/blkid
( exec -a magisk /system/bin/blkid --preinit-device )
mount --bind $V/magiskpolicy /system/bin/blkid
( exec -a magiskpolicy /system/bin/blkid --live --magisk )
echo "magiskpolicy_rc=$?"
mount --bind $V/magisk /system/bin/blkid
( exec -a magisk /system/bin/blkid --post-fs-data )
sleep 2
( exec -a magisk /system/bin/blkid --service )
sleep 2
( exec -a magisk /system/bin/blkid --boot-complete )
( exec -a magisk /system/bin/blkid -v )
mount --bind /system/bin/blkid $TMP/magisk
mount -t tmpfs -o mode=0755 tmpfs /system_ext/bin 2>/dev/null
ln -sf /system/bin/blkid /system_ext/bin/su
ln -sf /system/bin/blkid /system_ext/bin/magisk
ln -sf /system/bin/blkid /system_ext/bin/resetprop
ln -sf /system/bin/blkid /system_ext/bin/magiskpolicy
chcon u:object_r:system_file:s0 $V/magisk $V/magiskpolicy 2>/dev/null
chcon -R u:object_r:system_file:s0 /system_ext/bin 2>/dev/null
sed -i "s/^MAGISK_VER=.*/MAGISK_VER='0972f67d'/" $BIN/util_functions.sh 2>/dev/null
umount -l /product/bin 2>/dev/null
echo done
