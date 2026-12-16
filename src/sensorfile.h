#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace sensors {

struct Mareograph
{
    std::string name;
    double latitudeDegrees = 0.0;
    double longitudeDegrees = 0.0;
};

bool save(const std::filesystem::path &path,
          const std::vector<Mareograph> &mareographs,
          std::string &error);

bool load(const std::filesystem::path &path,
          std::vector<Mareograph> &mareographs,
          std::string &error);

}
