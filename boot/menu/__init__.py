# SPDX-License-Identifier: BSD-2-Clause-Patent
"""UEFI boot menu configuration generation and updates for unixnu.toml."""

from .config import (
    DEBUG_ARGS,
    DEFAULT_FALLBACK_TIMEOUT,
    DEFAULT_MULTI_TIMEOUT,
    LAYOUTS,
    SYSTEM_ORDER,
    LinuxEntry,
    MacosEntry,
    debug_channel,
    generate_unixnu_toml,
    installer_directory,
    parse_unixnu_toml,
    set_debug_channel,
    set_default_system,
    set_installer,
)

__all__ = [
    "DEBUG_ARGS",
    "DEFAULT_FALLBACK_TIMEOUT",
    "DEFAULT_MULTI_TIMEOUT",
    "LAYOUTS",
    "SYSTEM_ORDER",
    "LinuxEntry",
    "MacosEntry",
    "debug_channel",
    "generate_unixnu_toml",
    "installer_directory",
    "parse_unixnu_toml",
    "set_debug_channel",
    "set_default_system",
    "set_installer",
]
