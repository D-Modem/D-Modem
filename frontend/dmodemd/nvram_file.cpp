/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    nvram_file.cpp - the stored profile of the modem in a file
 *                     (nvram_file.h)
 *
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#endif

#include <log.h>

#include "nvram_file.h"

#define ERR(fmt, ...) fprintf(stderr, "error: " fmt, ##__VA_ARGS__)
#define DBG(fmt, ...) dcore::log_printf(1, fmt, ##__VA_ARGS__)

#ifdef _WIN32
/* (Windows: the file binary, not inherited.  picolibc, win32-picolibc,
   has O_CLOEXEC) */
#ifndef __PICOLIBC__
#define O_CLOEXEC (O_BINARY | O_NOINHERIT)
#endif
#endif

/* (the write bits of a file mode, where the C library has none of the
   group and the others: Windows) */
#ifndef S_IWGRP
#define S_IWGRP 0
#endif
#ifndef S_IWOTH
#define S_IWOTH 0
#endif

/* the largest stored profile that is read */
static const off_t NVRAM_MAX = 16384;

namespace dmd {

/* Makes the folder dir if it is not there. Returns true if it is there
   after the call. */
static bool make_dir(const std::string &dir)
{
#ifdef _WIN32
	/* (the Windows function: picolibc has no <direct.h>) */
	if (CreateDirectoryA(dir.c_str(), nullptr))
		return true;
	return GetLastError() == ERROR_ALREADY_EXISTS;
#else
	if (!mkdir(dir.c_str(), 0700))
		return true;
	return errno == EEXIST;
#endif
}

/* Gives the parent folder of path, or "" if it has none. */
static std::string parent_of(const std::string &path)
{
	size_t s = path.find_last_of("/\\");
	return s == std::string::npos || s == 0 ? std::string() :
						 path.substr(0, s);
}

/* see nvram_file.h */
std::string NvramFile::default_path(const char *name)
{
	std::string dir;
#ifdef _WIN32
	const char *app = getenv("APPDATA");
	if (!app || !*app)
		return std::string();
	dir = std::string(app) + "\\D-Modem";
	make_dir(dir);
	return dir + "\\" + name + ".nvram";
#else
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && *xdg == '/') {
		dir = xdg;
	} else if (home && *home) {
		dir = std::string(home) + "/.config";
		make_dir(dir);
	} else {
		return std::string();
	}
	dir += "/d-modem";
	make_dir(dir);
	return dir + "/" + name + ".nvram";
#endif
}

/* see nvram_file.h.  The file is made if it is not there; a file that
   cannot be made or read gives no NVRAM */
NvramFile::NvramFile(const std::string &path) : path_(path)
{
	if (path.empty())
		return;
	std::string dir = parent_of(path);
	if (!dir.empty())
		make_dir(dir);
	fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC,
		   S_IRUSR | S_IWUSR);
	struct stat st;
	if (fd_ >= 0 && !fstat(fd_, &st) &&
	    !(st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) {
		/* (a file marked read-only stays read-only, also for root) */
		ERR("'%s' is read-only; AT&W gives ERROR\n", path.c_str());
	} else if (fd_ >= 0) {
		writable_ = true;
	} else {
		int err = errno;
		fd_ = open(path.c_str(), O_RDONLY | O_CLOEXEC);
		if (fd_ < 0) {
			ERR("cannot open '%s': %s; the modem has no NVRAM "
			    "(AT&W is disabled)\n", path.c_str(), strerror(err));
			return;
		}
		ERR("cannot write '%s': %s; AT&W gives ERROR\n", path.c_str(),
		    strerror(err));
	}
	/* the contents read now: a file that cannot be read gives no
	   NVRAM, and no writes */
	char buf[4096];
	for (;;) {
		ssize_t n = ::read(fd_, buf, static_cast<unsigned>(sizeof(buf)));
		if (n == 0)
			break;
		if (n < 0 || static_cast<off_t>(text_.size() + n) > NVRAM_MAX) {
			ERR("cannot read '%s': %s; the modem has no NVRAM "
			    "(AT&W is disabled)\n", path.c_str(),
			    n < 0 ? strerror(errno) : "the file is too large");
			close(fd_);
			fd_ = -1;
			writable_ = false;
			text_.clear();
			return;
		}
		text_.append(buf, static_cast<size_t>(n));
	}
	readable_ = true;
	DBG("nvram: %s, %u bytes%s\n", path.c_str(),
	    static_cast<unsigned>(text_.size()),
	    writable_ ? "" : ", read-only");
}

/* see nvram_file.h */
NvramFile::~NvramFile()
{
	if (fd_ >= 0)
		close(fd_);
}

/* see dcore::Nvram: the contents as read at the open, or as written
   last */
bool NvramFile::read(std::string *text)
{
	if (!readable_ || text_.empty())
		return false;
	*text = text_;
	return true;
}

/* see dcore::Nvram: the file written from its start, then cut to the
   length of text */
bool NvramFile::write(const std::string &text)
{
	if (!writable_)
		return false;
	if (lseek(fd_, 0, SEEK_SET) < 0)
		return false;
	size_t done = 0;
	while (done < text.size()) {
		ssize_t n = ::write(fd_, text.data() + done,
				    static_cast<unsigned>(text.size() - done));
		if (n <= 0) {
			ERR("cannot write '%s': %s\n", path_.c_str(),
			    n < 0 ? strerror(errno) : "no space");
			return false;
		}
		done += static_cast<size_t>(n);
	}
	if (ftruncate(fd_, static_cast<off_t>(text.size()))) {
		ERR("cannot write '%s': %s\n", path_.c_str(), strerror(errno));
		return false;
	}
	text_ = text;
	return true;
}

} // namespace dmd
