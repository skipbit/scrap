# The scrap Coding Style Guide

This document establishes unified coding style standards for the scrap project.
Consistent code style improves code readability, maintainability, and team development efficiency.

## Core Principles

### Architectural Principles

The scrap project is designed based on the following principles:

- **Domain-Driven Design (DDD)**: Aggregate business logic in domain layers
- **Clean Architecture**: Control dependency directions and remain independent from external details
- **SOLID Principles**: Extensible and maintainable design

### Compilation Environment

- **C++ Standard**: C++23
- **Character Encoding**: UTF-8
- **Line Endings**: LF (Unix format)
- **Compilation Settings**: `-Wall -Wextra -Wpedantic -Werror`

## Naming Conventions

### Class, Struct, and Type Names

```cpp
class TemplateService {
    // ...
};

struct TemplateVariable {
    // ...
};

using ProjectPtr = std::unique_ptr<Project>;
```

- **Format**: `UpperCamelCase`
- **Principle**: Use nouns or noun phrases

### Function and Method Names

```cpp
class Template {
public:
    [[nodiscard]] const std::string& name() const;  // getter: no 'get' prefix
    void setName(const std::string& name);

    [[nodiscard]] std::expected<void, Error> loadFromFile(const std::filesystem::path& path) noexcept;
    [[nodiscard]] bool isValid() const noexcept;
    void processTemplate() const;
};
```

- **Format**: `lowerCamelCase`
- **Getters**: Do not use `get` prefix
- **Boolean functions**: Prefixes like `is`, `has`, `can` are recommended (not enforced)

### Variable Names

```cpp
class TemplateService {
private:
    std::string _name;              // private member
    std::filesystem::path _templatePath;

public:
    void processTemplate() {
        const auto fileName = _templatePath.filename();  // local variable
        const std::string templateName = "default";     // const-qualified
        // ...
    }
};
```

- **Format**: `lowerCamelCase`
- **Private members**: Leading underscore `_name`
- **Public members**: No underscore

### Namespaces

```cpp
namespace scrap {                    // root namespace: lowercase
namespace Template {                 // child namespace: CamelCase
namespace Model {

class TemplateVariable {
    // ...
};

} // Model
} // Template
} // scrap
```

- **Root namespace**: `scrap` (lowercase)
- **Child namespaces**: `CamelCase`
- **Indentation**: Do not indent namespace contents
- **Closing comments**: Add closing comments for long namespaces

### File Names

```cpp
// Template.h
#pragma once

// Template.cpp
#include "Template.h"
```

- **Format**: `UpperCamelCase`
- **Header files**: `.h` extension
- **Implementation files**: `.cpp` extension
- **Include guards**: Use `#pragma once`

## Include Guards

### Use #pragma once

```cpp
// Template.h
#pragma once

#include <string>
#include <vector>

class Template {
    // ...
};
```

- **Standard**: Always use `#pragma once` for include guards
- **Prohibition**: Do not use traditional `#ifndef`/`#define`/`#endif` guards
- **Placement**: Place `#pragma once` as the first line in header files

## Header/Implementation Separation

### Headers Contain Declarations Only

**CRITICAL RULE**: Header files (`.h`) must contain **declarations only**. All implementations, including any function body, must be placed in implementation files (`.cpp`), except those listed under Exceptions.

#### Correct Usage

```cpp
// Template.h - DECLARATIONS ONLY
#pragma once

#include <string>
#include <memory>

namespace scrap::Template::Model {

class Template {
public:
    Template();                                       // Declaration only
    ~Template();                                      // Declaration only
    Template(const Template& other);                  // Declaration only
    Template& operator=(const Template& other);       // Declaration only
    Template(Template&& other) noexcept;              // Declaration only
    Template& operator=(Template&& other) noexcept;   // Declaration only

    [[nodiscard]] std::string name() const noexcept;  // Declaration only
    void setName(const std::string& name);            // Declaration only
    [[nodiscard]] bool isValid() const noexcept;      // Declaration only

private:
    std::string _name;
    bool _isValid;
};

} // namespace scrap::Template::Model
```

```cpp
// Template.cpp - IMPLEMENTATIONS
#include "Template.h"

namespace scrap::Template::Model {

Template::Template() = default;                   // Implementation in .cpp

Template::~Template() = default;                  // Implementation in .cpp

Template::Template(const Template& other) = default;  // Implementation in .cpp

Template& Template::operator=(const Template& other) = default;

Template::Template(Template&& other) noexcept = default;

Template& Template::operator=(Template&& other) noexcept = default;

std::string Template::name() const noexcept       // Implementation in .cpp
{
    return _name;
}

void Template::setName(const std::string& name)   // Implementation in .cpp
{
    _name = name;
    _isValid = !name.empty();
}

bool Template::isValid() const noexcept           // Implementation in .cpp
{
    return _isValid;
}

} // namespace scrap::Template::Model
```

#### Prohibited in Headers

```cpp
// Template.h - WRONG: Contains implementations
#pragma once

class Template {
public:
    std::string name() const { return _name; }     // ❌ WRONG: Implementation in header

    void setName(const std::string& name) {        // ❌ WRONG: Implementation in header
        _name = name;
    }

private:
    std::string _name;
};
```

#### Exceptions

The following are the **ONLY** permitted implementations in headers:

1. **Pure virtual functions** (by definition, declarations only):
```cpp
virtual void process() = 0;                       // ✅ OK: Pure virtual
```

2. **constexpr functions** (required by C++ standard):
```cpp
[[nodiscard]] constexpr int getValue() const noexcept  // ✅ OK: constexpr requirement
{
    return _value;
}
```

3. **Template functions** (required by C++ standard):
```cpp
template<typename T>
void processTemplate(T&& value)                   // ✅ OK: Template requirement
{
    // implementation
}
```

4. **Defaulted and deleted functions in the class definition** (`= delete` must be on the first declaration, and `= default` there keeps a type trivial where its members allow):
```cpp
Template() = default;                             // ✅ OK: Defaulted in the class
Template(const Template& other) = delete;         // ✅ OK: Deleted in the class
```

#### Benefits of This Approach

- **Faster compilation**: Headers contain minimal code
- **Better ABI stability**: Implementation changes don't require recompilation
- **Cleaner interfaces**: Headers focus on contracts, not implementation
- **Easier testing**: Implementation can be easily mocked or replaced
- **Reduced dependencies**: Headers include only what they declare

#### Enforcement

This rule is enforced through:
- **Code reviews**: All PRs must follow this pattern
- **clang-tidy**: Configured to detect violations where possible
- **Team discipline**: Consistent application across the codebase

## Formatting Rules

### Indentation and Spacing

```cpp
namespace scrap {

class Template {
public:
    Template();
    ~Template();

private:
    std::string _name;
    int _value;
};

void function()
{
    if (condition) {
        doSomething();
    }

    for (const auto& item : items) {
        processItem(item);
    }
}

} // scrap
```

- **Indentation**: 4 spaces (no tabs)
- **Namespaces**: Do not indent contents
- **Access modifiers**: -4 space offset

### Brace Placement

```cpp
// K&R style (default)
class MyClass {
    // ...
};

if (condition) {
    doSomething();
} else {
    doOtherThing();
}

// Allman style (function definitions only)
void functionDefinition()
{
    // implementation
}

// Constructor with initializer list
MyClass::MyClass(const std::string& name, int value)
    : _name(name), _value(value)
{
    // constructor implementation
}
```

- **Default**: K&R style (opening brace on same line)
- **Function definitions**: Allman style (opening brace on new line)
- **Constructor initializers**: Colon on new line with indentation, initializers on same line when possible
- **Single statements**: Braces are optional

### Line and File Endings

```cpp
// Files must end with a newline (not a new empty line)
class Example {
    void method();
};
// newline here (EOF)
```

- **File endings**: Must end with a newline
- **Empty lines**: Do not indent
- **Trailing whitespace**: Remove
- **Line width**: aim for 140 characters, with no hard limit. `.clang-format` sets no `ColumnLimit`, so a line is never rewrapped to fit a width; go past 140 where breaking would hurt readability

## Error Handling

### Using std::expected

```cpp
#include <expected>

class FileLoader {
public:
    [[nodiscard]] std::expected<std::string, Error> loadFile(const std::filesystem::path& path) noexcept
    {
        if (!std::filesystem::exists(path)) {
            return std::unexpected(Error::FileNotFound);
        }

        // file loading process
        return content;
    }
};

// Usage example
auto result = loader.loadFile("template.toml");
if (!result) {
    // error handling
    handleError(result.error());
    return;
}

const auto content = result.value();
```

- **Principle**: Exceptions (`throw`) are prohibited
- **Error type**: Use `std::expected<T, Error>`
- **Return value checking**: Always check results

### Exception Prohibition

```cpp
// ❌ Prohibited
void badFunction() {
    throw std::runtime_error("Error occurred");
}

// ✅ Recommended
std::expected<void, Error> goodFunction() noexcept {
    if (errorCondition) {
        return std::unexpected(Error::InvalidOperation);
    }
    return {};
}
```

## Aggressive Use of const/constexpr

### Local Variables

```cpp
void processData() {
    const auto fileName = getFileName();           // const
    const std::string baseName = "template";      // const
    constexpr int maxRetries = 3;                 // constexpr

    // non-const only when modification is necessary
    int retryCount = 0;
}
```

### Member Functions

```cpp
class Template {
public:
    [[nodiscard]] const std::string& name() const noexcept;     // const + noexcept
    [[nodiscard]] bool isEmpty() const noexcept;

    void setName(const std::string& name) noexcept;

private:
    mutable std::string _cachedData;              // mutable when needed
};
```

- **Read-only**: Always use `const` or `constexpr`
- **Member functions**: Use `const` when not modifying state
- **Exception safety**: Use `noexcept` when not throwing exceptions

## Aggressive Use of PIMPL Pattern

### Header File

```cpp
// GitDriver.h
#pragma once

#include <memory>
#include <string>
#include <expected>

namespace scrap::Repository {

class GitDriver {
public:
    GitDriver();
    ~GitDriver();

    // Disable copy, enable move
    GitDriver(const GitDriver&) = delete;
    GitDriver& operator=(const GitDriver&) = delete;
    GitDriver(GitDriver&&) noexcept;
    GitDriver& operator=(GitDriver&&) noexcept;

    [[nodiscard]] std::expected<void, Error> clone(const std::string& url, const std::filesystem::path& path) noexcept;

private:
    class Impl;                    // forward declaration
    std::unique_ptr<Impl> _impl;   // PIMPL
};

} // Repository
```

### Implementation File

```cpp
// GitDriver.cpp
#include "GitDriver.h"
#include <git2.h>  // does not leak to header

namespace scrap::Repository {

class GitDriver::Impl {
public:
    git_repository* repo = nullptr;

    std::expected<void, Error> clone(const std::string& url, const std::filesystem::path& path) noexcept
    {
        // implementation using libgit2
        // implementation details do not leak to header
    }
};

GitDriver::GitDriver()
    : _impl(std::make_unique<Impl>())
{
}
GitDriver::~GitDriver() = default;
GitDriver::GitDriver(GitDriver&&) noexcept = default;
GitDriver& GitDriver::operator=(GitDriver&&) noexcept = default;

} // Repository
```

- **Purpose**: Ensure ABI safety, prevent header information leakage
- **Application**: Classes using external libraries
- **Special member functions**: Define appropriately

## Macro Restrictions

### Prohibit Constant Definitions

```cpp
// ❌ Prohibited
#define MAX_SIZE 100
#define VERSION_STRING "1.0.0"

// ✅ Recommended
constexpr int MaxSize = 100;
constexpr const char* VersionString = "1.0.0";

namespace Config {
    constexpr int DefaultBufferSize = 4096;
}
```

### Allow Only Utility Macros

```cpp
// ✅ Allowed utility macro examples
#define SCRAP_STRINGIFY(x) #x
#define SCRAP_CONCATENATE(a, b) a##b

// Debug build only macros
#ifdef DEBUG
#define SCRAP_DEBUG_PRINT(x) std::cout << x << std::endl
#else
#define SCRAP_DEBUG_PRINT(x)
#endif
```

## Aggressive Function Qualification

### noexcept Specification

```cpp
class TemplateService {
public:
    // Functions that don't throw exceptions
    [[nodiscard]] const std::string& name() const noexcept;
    [[nodiscard]] bool isValid() const noexcept;
    void clear() noexcept;

    // May return errors but don't throw exceptions
    [[nodiscard]] std::expected<Template, Error> loadTemplate(const std::string& name) noexcept;
};
```

### Using constexpr

```cpp
class MathUtils {
public:
    [[nodiscard]] static constexpr int square(int x) noexcept {
        return x * x;
    }

    [[nodiscard]] static constexpr bool isPowerOfTwo(int x) noexcept {
        return x > 0 && (x & (x - 1)) == 0;
    }
};

// Compile-time calculation
constexpr int result = MathUtils::square(5);  // 25 calculated at compile time
```

## Attributes

### Marking Results with [[nodiscard]]

```cpp
// ✅ A function a header declares that returns a value
[[nodiscard]] std::expected<Template, Error> loadTemplate(const std::string& name) noexcept;
[[nodiscard]] std::string renderSummary(const BuildSummary& summary);
[[nodiscard]] virtual int execute(const InvocationContext& ctx) = 0;

// ✅ Assignment operators and defaulted comparisons go without it
TemplateStore& operator=(TemplateStore&& other) noexcept;
bool operator==(const Version& other) const = default;
```

- **Header declarations**: Mark every function a header under `src/` declares that returns a value with `[[nodiscard]]`, so the compiler stops a caller that drops the result
- **Exceptions**: Copy and move assignment operators, and comparison operators that are defaulted
- **Source files**: A function declared only in a source file may go without it
- **Tests**: A helper the tests declare in a header may go without it

### Unused Parameters and Variables

```cpp
// ✅ Name it and mark it [[maybe_unused]]
std::string hintFor([[maybe_unused]] const UrlRefused& error)
{
    return std::string{ RetryHint };
}

// ✅ A lambda may leave out the name of a parameter its caller requires
entry.createHandler = [](const ParsedOptions&) -> std::unique_ptr<CommandHandler> {
    return std::make_unique<CleanCommandHandler>();
};

// ✅ A declaration in a header may leave out a name its definition gives
void setName(const std::string&);

void ClassName::setName(const std::string& name) {
    _name = name;
}

// ❌ Commenting out the name
void callback(int /*unused*/, const std::string& message);

// ❌ Casting to void
static_cast<void>(code);
```

- **Checks**: No check keeps this form; reviews do

### Discarding a Result on Purpose

```cpp
#include <tuple>

// ✅ The only way to drop a result
std::ignore = std::fflush(nullptr);

// ❌ Casting to void
(void)std::fflush(nullptr);
static_cast<void>(written);
```

- **Why**: clang-tidy rejects `(void)` on a function that returns `std::expected` (`bugprone-unused-return-value`), and `std::ignore =` passes it and the compiler alike, whatever the function returns

## Comments and Documentation

### Doxygen Style

Doxygen tags (`@brief`, `@param`, `@return`, ...) belong on declarations in
header files only. Implementation files use plain comment blocks without
Doxygen tags: the documentation lives with the declaration, so it is not
duplicated — and cannot diverge — in the definition.

```cpp
// Header file (.h) — Doxygen tags on declarations
/**
 * @brief Template loading and processing service
 *
 * This class provides functionality to load templates from various sources,
 * process template variables, and generate project files.
 */
class TemplateService {
public:
    /**
     * @brief Load a template by name
     * @param name Template name or source/name format
     * @return Template if found, error otherwise
     * @throws None (uses std::expected)
     */
    [[nodiscard]] std::expected<Template, Error> loadTemplate(const std::string& name) noexcept;

private:
    std::string _defaultSource;  ///< Default template source name
};
```

```cpp
// Implementation file (.cpp) — plain comment block, no Doxygen tags
/**
 * Load a template by name.
 */
std::expected<Template, Error> TemplateService::loadTemplate(const std::string& name) noexcept
{
    // ...
}
```

### Inline Comments

```cpp
void processTemplate() {
    // Phase 1: Parse template metadata
    const auto metadata = parseMetadata();

    // Phase 2: Resolve template variables
    auto variables = resolveVariables(metadata);

    // Phase 3: Generate output files
    generateFiles(variables);
}
```

## Type Safety and Modern C++

### Using Smart Pointers

```cpp
class ResourceManager {
private:
    std::unique_ptr<Resource> _resource;              // exclusive ownership
    std::shared_ptr<SharedResource> _sharedResource;  // shared ownership
    std::weak_ptr<Observer> _observer;                // weak reference

public:
    [[nodiscard]] std::unique_ptr<Resource> createResource() {
        return std::make_unique<Resource>();
    }
};
```

### Utilizing Type Aliases

```cpp
namespace scrap::Template {
    using VariableMap = std::unordered_map<std::string, std::string>;
    using TemplatePtr = std::unique_ptr<Template>;
    using LoadResult = std::expected<Template, Error>;
}
```

### Using Range-based for

```cpp
void processTemplates(const std::vector<Template>& templates) {
    for (const auto& tmpl : templates) {
        processTemplate(tmpl);
    }

    // When index is needed
    for (std::size_t i = 0; const auto& tmpl : templates) {
        processTemplate(i, tmpl);
        ++i;
    }
}
```

## Performance Guidelines

### Move Semantics

```cpp
class Template {
public:
    void setName(std::string name) {  // pass by value
        _name = std::move(name);      // move
    }

    [[nodiscard]] std::vector<std::string> getTags() && {  // rvalue-only
        return std::move(_tags);
    }

private:
    std::string _name;
    std::vector<std::string> _tags;
};
```

### Avoiding Unnecessary Copies

```cpp
// ✅ Recommended
void processLargeData(const std::vector<LargeObject>& data) {
    for (const auto& item : data) {  // receive by reference
        process(item);
    }
}

// ❌ Avoid
void processLargeData(std::vector<LargeObject> data) {  // unnecessary copy
    for (auto item : data) {  // further unnecessary copy
        process(item);
    }
}
```

## Summary

This coding style guide was established to improve the quality and maintainability of the scrap project.
By having all team members follow these rules, we can maintain a consistent and readable codebase.

If you have any questions or suggestions regarding the style, please contact the project maintainers.
