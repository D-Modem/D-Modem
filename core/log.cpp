/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    log.cpp - the modem's debug output (log.h), in place of
 *              slmodemd's modem_debug.c
 *
 */

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <ctime>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dsplibs.h>

#include "dm_types.h"
#include "log.h"

#ifdef O_BINARY
#define LOG_O_BINARY O_BINARY
#else
#define LOG_O_BINARY 0
#endif

/* the data pumps' level (dsplibs.h) */
unsigned int dsplibs_debug_level = 0;

namespace dcore {

u32 log_level = 0;
u32 log_data_level = 0;

static void (*hook)(const char *line);
static int log_fd = -1;

/* a record of the binary log: the modem (its address), the category
   (LogData), the octets that follow */
struct LogHeader {
	u32 modem_id;
	u32 id;
	u32 length;
};

/* the lines to fn (without their time stamp), or to stderr (NULL) */
void log_set_hook(void (*fn)(const char *line))
{
	hook = fn;
}

/* the lines go to a hook */
bool log_hooked()
{
	return hook != nullptr;
}

/* a record of count octets to the binary log, if it is open and id is
   up to log_data_level */
void log_data(const void *who, u16 id, const void *data, s32 count)
{
	LogHeader hdr;
	if (id > log_data_level || log_fd < 0)
		return;
	hdr.modem_id = static_cast<u32>(reinterpret_cast<uintptr_t>(who));
	hdr.id = id;
	hdr.length = count;
	if (write(log_fd, &hdr, sizeof(hdr)) < 0 ||
	    write(log_fd, data, count) < 0)
		fprintf(stderr, "log_data: cannot write: %s\n",
			strerror(errno));
}

/* a line with a time stamp (s modulo 1000, us): to the binary log when
   it is on, to the hook (without the stamp) or stderr when level is up
   to log_level; returns the length without the stamp (511 octets at
   most with it) */
s16 log_vprintf(u32 level, const char *fmt, va_list args)
{
	char line[512];
	struct timespec ts;
	int i, len;
	clock_gettime(CLOCK_REALTIME, &ts);
	i = snprintf(line, sizeof(line), "<%03ld.%06ld> ",
		     static_cast<long>(ts.tv_sec % 1000), ts.tv_nsec / 1000);
	len = vsnprintf(line + i, sizeof(line) - i, fmt, args);
	if (len < 0)
		return len;
	if (len > static_cast<int>(sizeof(line)) - i - 1)
		len = sizeof(line) - i - 1;
	if (log_data_level)
		log_data(nullptr, LOG_TEXT, line, len + i);
	if (level <= log_level) {
		if (hook)
			hook(line + i);
		else
			fputs(line, stderr);
	}
	return len;
}

/* see log.h */
void log_line(const char *line)
{
	if (hook)
		hook(line);
	else
		fputs(line, stderr);
}

/* log_vprintf() with the arguments */
s16 log_printf(u16 level, const char *fmt, ...)
{
	va_list args;
	s16 len;
	va_start(args, fmt);
	len = log_vprintf(level, fmt, args);
	va_end(args);
	return len;
}

/* Open the binary log file name for writing, and make it empty. The
   file gets the mode 0600 when it is made. Where the system has
   O_NOFOLLOW, the function does not follow a symbolic link, and it does
   not make empty a file that is not a regular file or that has more
   than one link. Returns the descriptor, or -1 (errno set) */
static int open_log_file(const char *name)
{
#if defined(O_NOFOLLOW) && !defined(_WIN32)
	/* (O_NONBLOCK: a FIFO does not stop the open) */
	int fd = open(name, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK |
		      LOG_O_BINARY, S_IRUSR | S_IWUSR);
	struct stat st;
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
		close(fd);
		errno = EPERM;
		return -1;
	}
	int fl = fcntl(fd, F_GETFL);
	if (ftruncate(fd, 0) ||
	    (fl >= 0 && fcntl(fd, F_SETFL, fl & ~O_NONBLOCK))) {
		int e = errno;
		close(fd);
		errno = e;
		return -1;
	}
	return fd;
#else
	/* (binary: Windows' creat() would make it text) */
	return open(name, O_WRONLY | O_CREAT | O_TRUNC | LOG_O_BINARY,
		    S_IRUSR | S_IWUSR);
#endif
}

/* the pumps' level follows the modem's; with log_data_level, the
   binary log dmodem.log[.suffix] in the current directory (and the
   pumps at level 3 at least); -1 if it cannot be created */
s16 log_open(const char *suffix)
{
	char name[PATH_MAX];
	dsplibs_debug_level = log_level;
	if (!log_data_level)
		return 0;
	if (suffix)
		snprintf(name, sizeof(name), "dmodem.log.%s", suffix);
	else
		snprintf(name, sizeof(name), "dmodem.log");
	log_fd = open_log_file(name);
	if (log_fd < 0) {
		fprintf(stderr, "cannot create `%s': %s\n", name,
			strerror(errno));
		return -1;
	}
	if (dsplibs_debug_level < 3)
		dsplibs_debug_level = 3;
	return 0;
}

/* the binary log closed */
void log_close()
{
	if (log_fd >= 0) {
		close(log_fd);
		log_fd = -1;
	}
}

} // namespace dcore

/* the data pumps' lines: printed when their level is up to the modem's */
int dsplibs_debug_printf(const char *fmt, ...)
{
	va_list args;
	int len;
	va_start(args, fmt);
	len = dcore::log_vprintf(dsplibs_debug_level, fmt, args);
	va_end(args);
	return len;
}
