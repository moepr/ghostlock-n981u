#!/system/bin/sh
# N981U live policy 5 条（每次重启后必做；需 root）
MP=/data/local/tmp/gl/magiskpolicy_real
mount --bind $MP /system/bin/vdc
for r in \
  "allow zygote magisk_file file { ioctl read write getattr map open }" \
  "allow zygote magisk_file dir { read getattr open search }" \
  "allow zygote magisk fd use" \
  "allow zygote magisk file { ioctl read write getattr map open }" \
  "allow zygote domain fd use"; do
  ( exec -a magiskpolicy /system/bin/vdc --live "$r" ) 2>&1
  echo "rc=$?"
done
umount -l /system/bin/vdc
