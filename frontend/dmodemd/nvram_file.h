/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    nvram_file.h - the NVRAM of the modem (dcore::Nvram) in a file:
 *                   the stored profile of AT&W, for dmodemd and the
 *                   built-in modem of the desktop app
 *
 *    The file opens one time, before dmodemd drops the rights of root,
 *    and stays open.  These rules apply:
 *    - The file can be read and written: AT&W writes it.
 *    - The file is read-only: ATZ reads it, AT&W gives ERROR.
 *    - The file cannot be created, or cannot be read: there is no
 *      NVRAM.  AT&W gives ERROR.
 *
 */
#ifndef DMODEMD_NVRAM_FILE_H
#define DMODEMD_NVRAM_FILE_H

#include <string>

#include <dcore.h>

namespace dmd {

class NvramFile final : public dcore::Nvram {
public:
	/* Opens the file at path (and makes its folder). */
	explicit NvramFile(const std::string &path);
	/* Closes the file. */
	~NvramFile();
	NvramFile(const NvramFile &) = delete;
	NvramFile &operator=(const NvramFile &) = delete;

	/* Gives the file of the modem called name when dmodemd has no
	   --nvram: %APPDATA%\D-Modem\<name>.nvram on Windows,
	   $XDG_CONFIG_HOME/d-modem/<name>.nvram or
	   ~/.config/d-modem/<name>.nvram on other systems.  Gives "" when
	   there is no home folder. */
	static std::string default_path(const char *name);

	/* Gives true if the file can be read. */
	bool readable() const { return readable_; }
	/* Gives true if the file can be written. */
	bool writable() const { return writable_; }

	/* see dcore::Nvram */
	bool read(std::string *text) override;
	bool write(const std::string &text) override;

private:
	std::string path_;
	int fd_ = -1;
	bool readable_ = false, writable_ = false;
	std::string text_;      /* the contents, as read at the open */
};

} // namespace dmd

#endif
