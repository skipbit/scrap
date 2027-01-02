#include "mold/Mold.h"

#include <string>

namespace scrap::Mold {

std::string versionDirectoryName(const Mold& mold)
{
    return (mold.revision == 0) ? mold.version : (mold.version + "+" + std::to_string(mold.revision));
}

}  // namespace scrap::Mold
