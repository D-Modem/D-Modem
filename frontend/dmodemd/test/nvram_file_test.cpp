/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    nvram_file_test - the stored profile in a file (nvram_file.h): a
 *                      file that is made, written and read again; a
 *                      read-only file; a file that cannot be made; the
 *                      default path; --nvram and DMODEM_NVRAM
 *
 */

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <ftw.h>
#endif

#include <gtest/gtest.h>

#include "nvram_file.h"
#include "options.h"

/* Makes a new empty folder for one test, and removes the folder and
   all its contents when the test ends.  (The tests make sub-folders,
   read-only files and the d-modem folder of default_path() in it.) */
class TempDir {
public:
	/* Makes the folder.  path() is "" if the folder cannot be made. */
	TempDir() : path_(make()) {}
	/* Removes the folder and all its contents. */
	~TempDir() { if (!path_.empty()) remove_tree(path_); }
	TempDir(const TempDir &) = delete;
	TempDir &operator=(const TempDir &) = delete;

	/* Gives the full name of the folder. */
	const std::string &path() const { return path_; }

private:
	/* Makes a new folder with a unique name in the temporary folder. */
	static std::string make()
	{
#ifdef _WIN32
		/* (MSVC and the retro C libraries have no mkdtemp()) */
		static unsigned n;
		char base[MAX_PATH];
		if (!GetTempPathA(sizeof(base), base))
			return "";
		for (;;) {
			std::string d = std::string(base) +
				"nvram_file_test." +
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

#ifdef _WIN32
	/* Removes a folder and all its contents.  A read-only file is made
	   writable first: Windows does not delete a read-only file. */
	static void remove_tree(const std::string &dir)
	{
		WIN32_FIND_DATAA fd;
		HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
		if (h != INVALID_HANDLE_VALUE) {
			do {
				std::string n = fd.cFileName;
				if (n == "." || n == "..")
					continue;
				std::string p = dir + "\\" + n;
				if (fd.dwFileAttributes &
				    FILE_ATTRIBUTE_DIRECTORY) {
					remove_tree(p);
				} else {
					SetFileAttributesA(p.c_str(),
						FILE_ATTRIBUTE_NORMAL);
					DeleteFileA(p.c_str());
				}
			} while (FindNextFileA(h, &fd));
			FindClose(h);
		}
		RemoveDirectoryA(dir.c_str());
	}
#else
	/* Removes one item of the tree; nftw() gives the contents of a
	   folder before the folder (FTW_DEPTH). */
	static int remove_one(const char *p, const struct stat *,
			      int, struct FTW *)
	{
		remove(p);
		return 0;
	}

	/* Removes a folder and all its contents.  It does not follow
	   symbolic links (FTW_PHYS). */
	static void remove_tree(const std::string &dir)
	{
		nftw(dir.c_str(), remove_one, 16, FTW_DEPTH | FTW_PHYS);
	}
#endif

	std::string path_;
};

/* A new file is made; what is written is read again after the next
   open. */
TEST(NvramFile, MadeWrittenRead)
{
	TempDir tmp;
	const std::string &dir = tmp.path();
	std::string path = dir + "/sub/m.nvram";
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
	TempDir tmp;
	const std::string &dir = tmp.path();
	std::string path = dir + "/m.nvram";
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
	TempDir tmp;
	const std::string &dir = tmp.path();
	std::string block = dir + "/file";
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
	TempDir tmp;
	const std::string &dir = tmp.path();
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
	TempDir tmp;
	const std::string &dir = tmp.path();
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

/* Gives the file of the stored profile for the command line args (no
   program name). */
static std::string nvram_option(std::initializer_list<const char *> args)
{
	std::vector<char *> argv;
	argv.push_back(const_cast<char *>("dmodemd"));
	for (const char *a : args)
		argv.push_back(const_cast<char *>(a));
	argv.push_back(nullptr);
	dmd::Options opt;
	dmd::parse_options(static_cast<int>(argv.size() - 1), argv.data(), opt);
	return opt.nvram ? opt.nvram : "(default)";
}

/* DMODEM_NVRAM sets the file when there is no --nvram; --nvram wins */
TEST(NvramFile, Environment)
{
	unsetenv("DMODEM_NVRAM");
	EXPECT_EQ(nvram_option({}), "(default)");
	EXPECT_EQ(nvram_option({"--nvram", "/a.nvram"}), "/a.nvram");
	setenv("DMODEM_NVRAM", "/b.nvram", 1);
	EXPECT_EQ(nvram_option({}), "/b.nvram");
	EXPECT_EQ(nvram_option({"--nvram", "/a.nvram"}), "/a.nvram");
	EXPECT_EQ(nvram_option({"--nvram=none"}), "none");
	setenv("DMODEM_NVRAM", "none", 1);
	EXPECT_EQ(nvram_option({}), "none");
	setenv("DMODEM_NVRAM", "", 1);
	EXPECT_EQ(nvram_option({}), "(default)");
	unsetenv("DMODEM_NVRAM");
}
#endif
