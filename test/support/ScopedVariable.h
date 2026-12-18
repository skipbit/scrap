#pragma once

#include <optional>
#include <string>

namespace scrap::TestSupport {

/**
 * Set an environment variable for a test's lifetime, and put it back.
 */
class ScopedVariable {
public:
    ScopedVariable(std::string name, const std::string& value);
    ScopedVariable(const ScopedVariable&) = delete;
    ScopedVariable& operator=(const ScopedVariable&) = delete;
    ScopedVariable(ScopedVariable&&) = delete;
    ScopedVariable& operator=(ScopedVariable&&) = delete;
    ~ScopedVariable();

private:
    std::string _name;
    std::optional<std::string> _previous;
};

}  // namespace scrap::TestSupport
