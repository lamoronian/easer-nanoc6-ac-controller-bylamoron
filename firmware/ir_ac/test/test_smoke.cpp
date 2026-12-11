// 骨組みの確認：中核の irdef::loadModel が、models の ARC469A19 の JSON（build/arc469a19.json）を読めること
#include <fstream>
#include <sstream>

#include "irdef/model.h"
#include "minitest.h"

TEST(smoke_load_arc469a19) {
  std::ifstream f("build/arc469a19.json", std::ios::binary);
  ASSERT_TRUE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  irdef::Model model;
  irdef::Error err;
  const bool loaded = irdef::loadModel(ss.str().c_str(), model, err);
  if (!loaded) std::cerr << "loadModel: " << err.code << ": " << err.message << "\n";
  ASSERT_TRUE(loaded);
  ASSERT_EQ(model.name, std::string("daikin-arc469a19"));
}
