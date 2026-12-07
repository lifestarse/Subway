#!/bin/bash
# Starts frida-server on the Android side (needs su). Android env (BOOTCLASSPATH etc.) is copied from zygote,
# because the chroot environment lacks it and frida-server aborts without it.
cp -u /root/subway-bot/frida-server /data/local/tmp/fs-arm64
chmod 755 /data/local/tmp/fs-arm64
nsenter -t 1 -m -- /debug_ramdisk/su -c 'killall fs-arm64 2>/dev/null; Z=$(pidof zygote64); while IFS= read -r -d "" kv; do case "$kv" in *CLASSPATH=*|ANDROID_*|PATH=*|SYSTEMSERVERCLASSPATH=*) export "$kv";; esac; done < /proc/$Z/environ; nohup /data/local/tmp/fs-arm64 -l 127.0.0.1:27042 </dev/null >/dev/null 2>&1 &'
sleep 3
(exec 3<>/dev/tcp/127.0.0.1/27042) 2>/dev/null && echo "frida-server: OK on 127.0.0.1:27042" || echo "frida-server: NOT listening"
