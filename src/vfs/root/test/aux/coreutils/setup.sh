# Produce guest observations; installed.wast owns every assertion.
: > /tmp/coreutils-status
printf 'alpha\n' > /tmp/coreutils-input
printf 'a\n' > /tmp/coreutils-a
printf 'b\n' > /tmp/coreutils-b
/usr/bin/basename /tmp/path/sample.txt .txt > /tmp/coreutils-basename.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/cat /tmp/coreutils-input > /tmp/coreutils-cat.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/chmod 640 /tmp/coreutils-input > /tmp/coreutils-chmod.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/ls -l /tmp/coreutils-input > /tmp/coreutils-mode.out
/usr/bin/date -u -d @0 '+%Y-%m-%d %H:%M:%S' > /tmp/coreutils-date.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/dirname /tmp/path/sample.txt > /tmp/coreutils-dirname.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/echo -n coreutils > /tmp/coreutils-echo.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/false > /tmp/coreutils-false.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/ls -1 -d /tmp/coreutils-a /tmp/coreutils-b > /tmp/coreutils-ls.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/printf '%04d %s\n' 7 done > /tmp/coreutils-printf.out
printf '%s\n' "$?" >> /tmp/coreutils-status
cd /tmp
/usr/bin/pwd -P > /tmp/coreutils-pwd.out
printf '%s\n' "$?" >> /tmp/coreutils-status
cd /root
/usr/bin/sleep 0 > /tmp/coreutils-sleep.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/true > /tmp/coreutils-true.out
printf '%s\n' "$?" >> /tmp/coreutils-status
/usr/bin/wc -c < /tmp/coreutils-input > /tmp/coreutils-wc.out
printf '%s\n' "$?" >> /tmp/coreutils-status
