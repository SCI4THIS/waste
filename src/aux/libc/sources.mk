# Guest C helpers compiled into the production PIC library.
# allocator.c is added by libc.mk.
LIBC_C_SOURCES := \
	stdio.c stdio-streams.c wchar.c wide-format.c locale.c identity.c credentials.c string.c math.c fenv.c quad.c \
	stdlib.c environment.c integer.c floating.c abort.c exit.c callback-admission.c immediate-exit.c pattern.c misc.c time.c calendar-text.c clock.c termcap.c termios.c dirent.c \
	netdb.c inet.c dlfcn.c unistd.c uname.c sched.c process.c spawn.c signal.c alarm.c sysconf.c mman.c memory-probe.c realpath.c sys/random.c sys/resource.c \
	sys/select.c sys/poll.c sys/ioctl.c sys/socket.c sys/uio.c sys/msg.c mqueue.c aio.c wait.c scalar-call.c pthread.c thread-info.c pthread-key.c thread-finalize.c once.c mutex.c condition.c semaphore.c rwlock.c atfork.c
