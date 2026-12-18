#include "support/ScopedVariable.h"

#include <cstdlib>
#include <string>
#include <utility>

namespace scrap::TestSupport {

ScopedVariable::ScopedVariable(std::string name, const std::string& value)
    : _name(std::move(name))
{
    if (const char* previous = std::getenv(_name.c_str()); previous != nullptr) {
        _previous = previous;
    }
    ::setenv(_name.c_str(), value.c_str(), 1);
}

ScopedVariable::~ScopedVariable()
{
    if (_previous.has_value()) {
        ::setenv(_name.c_str(), _previous->c_str(), 1);
    } else {
        ::unsetenv(_name.c_str());
    }
}

}  // namespace scrap::TestSupport
