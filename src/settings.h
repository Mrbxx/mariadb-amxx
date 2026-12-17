// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#pragma once

#include <string>

enum class TlsMode {
	Off,
	Auto,
	Verify,
	Invalid,
};

struct Settings {
	unsigned int timeout = 60;
	TlsMode tls = TlsMode::Off;
	std::string tlsCa;
	std::string charset = "latin1";
};

Settings ReadSettings();
