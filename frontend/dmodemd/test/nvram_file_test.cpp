/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    nvram_file_test - the stored profile in a file (nvram_file.h): a
 *                      file that is made, written and read again; a
 *                      read-only file; a file that cannot be made; the
 *                      default path
 *
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <gtest/gtest.h>

#include "nvram_file.h"

/* Gives a new empty folder for one test. */
static std::string temp_dir()
{
#ifdef _WIN32
	/* (MSVC and the retro C libraries have no mkdtemp()) */
	static unsigned n;
	char base[MAX_PATH];
	if (!GetTempPathA(sizeof(base), base))
		return "";
	for (;;) {
		std::string d = std::string(base) + "nvram_file_test." +
			std::to_string(GetCurrentProcessId()) + "." +
			std::to_string(n++);
		if (CreateDirectoryA(d.c_str(), nullptr))
			return d;
		if (GetLastError() != ERROR_ALREADY_EXISTS)
			return "";
	}
#else
	char t[] = "/tmp/nvram_file_test.XXXXXX";
	char *d = mkdtemp(t);
	return d ? d : "";
#endif
}

/* A new file is made; what is written is read again after the next
   open. */
TEST(NvramFile, MadeWrittenRead)
{
	std::string dir = temp_dir(), path = dir + "/sub/m.nvram";
	{
		dmd::NvramFile f(path);
		EXPECT_TRUE(f.readable());
		EXPECT_TRUE(f.writable());
		std::string t;
		EXPECT_FALSE(f.read(&t));
		EXPECT_TRUE(f.write("ATE0S0=2\n"));
		EXPECT_TRUE(f.write("ATE0\n"));
	}
	dmd::NvramFile f(path);
	std::string t;
	ASSERT_TRUE(f.read(&t));
	EXPECT_EQ(t, "ATE0\n");
}

/* A read-only file is read, and a write fails with no change. */
TEST(NvramFile, ReadOnly)
{
	std::string dir = temp_dir(), path = dir + "/m.nvram";
	FILE *fp = fopen(path.c_str(), "wb");
	ASSERT_TRUE(fp);
	fputs("ATS0=1\n", fp);
	fclose(fp);
	chmod(path.c_str(), 0444);
	dmd::NvramFile f(path);
	EXPECT_TRUE(f.readable());
	EXPECT_FALSE(f.writable());
	EXPECT_FALSE(f.write("ATE0\n"));
	std::string t;
	ASSERT_TRUE(f.read(&t));
	EXPECT_EQ(t, "ATS0=1\n");
}

/* A file that cannot be made (its folder is a file): no NVRAM. */
TEST(NvramFile, CannotBeMade)
{
	std::string dir = temp_dir(), block = dir + "/file";
	FILE *fp = fopen(block.c_str(), "w");
	ASSERT_TRUE(fp);
	fclose(fp);
	dmd::NvramFile f(block + "/m.nvram");
	EXPECT_FALSE(f.readable());
	EXPECT_FALSE(f.writable());
	EXPECT_FALSE(f.write("ATE0\n"));
	std::string t;
	EXPECT_FALSE(f.read(&t));
}

/* A file that cannot be read (a folder): no NVRAM, and no writes. */
TEST(NvramFile, CannotBeRead)
{
	std::string dir = temp_dir();
	dmd::NvramFile f(dir);
	EXPECT_FALSE(f.readable());
	EXPECT_FALSE(f.writable());
}

#ifndef _WIN32
/* The default: $XDG_CONFIG_HOME/d-modem, else ~/.config/d-modem.  (On
   Windows the default is %APPDATA%\D-Modem; the C libraries of the
   Windows builds have no setenv() to change it here.) */
TEST(NvramFile, DefaultPath)
{
	std::string dir = temp_dir();
	setenv("XDG_CONFIG_HOME", dir.c_str(), 1);
	EXPECT_EQ(dmd::NvramFile::default_path("dmodem0"),
		  dir + "/d-modem/dmodem0.nvram");
	struct stat st;
	EXPECT_EQ(stat((dir + "/d-modem").c_str(), &st), 0);
	unsetenv("XDG_CONFIG_HOME");
	setenv("HOME", dir.c_str(), 1);
	EXPECT_EQ(dmd::NvramFile::default_path("dmodem0"),
		  dir + "/.config/d-modem/dmodem0.nvram");
	unsetenv("HOME");
	EXPECT_EQ(dmd::NvramFile::default_path("dmodem0"), "");
}
#endif
