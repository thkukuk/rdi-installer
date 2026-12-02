// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

extern int exec_cmd(bool use_ncurses, const char *cmd, ...);
extern int exec_cmdv(bool use_ncurses, const char *cmd, char *const argv[]);
