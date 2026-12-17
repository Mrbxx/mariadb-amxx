// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "settings.h"
#include "amxxmodule.h"

#include <cstdlib>
#include <strings.h>

static std::string Read(const char *name)
{
	const char *value = MF_GetLocalInfo(name, "");
	return value ? value : "";
}

Settings ReadSettings()
{
	Settings s;

	int timeout = atoi(Read("mysql_timeout").c_str());
	if (timeout > 0)
		s.timeout = static_cast<unsigned int>(timeout);

	std::string tls = Read("mysql_tls");
	if (tls.empty() || !strcasecmp(tls.c_str(), "off"))
		s.tls = TlsMode::Off;
	else if (!strcasecmp(tls.c_str(), "auto"))
		s.tls = TlsMode::Auto;
	else if (!strcasecmp(tls.c_str(), "verify"))
		s.tls = TlsMode::Verify;
	else
		s.tls = TlsMode::Invalid;

	s.tlsCa = Read("mysql_tls_ca");

	std::string charset = Read("mysql_charset");
	if (!charset.empty())
		s.charset = charset;

	return s;
}
