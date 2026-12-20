#include "toolchain/driver/TomlText.h"

#include <toml++/toml.hpp>

#include <sstream>
#include <string>

namespace scrap::Toolchain {

std::string tomlText(const toml::table& table)
{
    std::ostringstream written;
    written << toml::toml_formatter{ table, toml::toml_formatter::default_flags & ~toml::format_flags::indent_sub_tables };
    std::string text = written.str();
    if (! text.empty()) {
        text += '\n';
    }
    return text;
}

}  // namespace scrap::Toolchain
