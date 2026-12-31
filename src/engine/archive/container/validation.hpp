#pragma once
#include <string>

namespace shp {
[[noreturn]] void fail(const std::string& reason);
void require(bool ok,const std::string& reason="索引或数据不完整");
void checkPath(const std::string& name);
}
