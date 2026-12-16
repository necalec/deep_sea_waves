#pragma once

#include "icosphere.h"
#include "terrainfile.h"

#include <filesystem>
#include <string>

namespace terrain {

bool importNetCdf(const std::filesystem::path &sourcePath,
                  const std::filesystem::path &targetPath,
                  const globe::Icosphere &mesh,
                  std::string &error,
                  const ProgressCallback &progress = {});

}
