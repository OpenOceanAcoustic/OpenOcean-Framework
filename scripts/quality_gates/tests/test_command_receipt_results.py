"""Focused tool-private receipt regression; requires the exported native SDK."""
from pathlib import Path
import subprocess
import tempfile
import unittest


def _run_receipt_regression(tmp_path: Path) -> None:
    root = Path(__file__).resolve().parents[3]
    sdk = root / "bin/sdk/cmake"
    if not sdk.exists():
        raise unittest.SkipTest("Build openocean_sdk_bundle first")
    (tmp_path / "regression.cpp").write_text(r'''
#include "command_receipts.hpp"
#include <fstream>
#include <iostream>
using openocean::app_host::CommandReceipts;
using Json=CommandReceipts::Json;
int main(int argc,char**argv) {
 try {
  if(argc!=2) return 2;
  std::filesystem::path root=argv[1];
  CommandReceipts store(root);
  Json request{{"id","large"},{"command","create_session"}};
  if(store.claim(request,42)) return 3;
  store.executing("large");
  Json response{{"id","large"},{"command","create_session"},{"ok",true},{"result",std::string(32000,'x')}};
  store.finish("large",response,false);
  CommandReceipts restarted(root);
  if(nlohmann::json(restarted.result("large"))!=nlohmann::json(response) || !restarted.query("large").contains("response_ref")) return 4;
  if(!restarted.claim(request,43)) return 5;
  bool rejected=false;
  try { restarted.finish("large",response,false); } catch(...) {rejected=true;}
  if(!rejected) return 6;
  for(auto const& e:std::filesystem::recursive_directory_iterator(root)) {
   if(e.path().filename()=="response.json") { std::ofstream out(e.path()); out<<"{}"; }
  }
  rejected=false;
  try { (void)restarted.result("large"); } catch(...) {rejected=true;}
  if(!rejected) return 7;
  std::cout<<"large result, restart, duplicate, immutable completion, corruption: passed\n";
 } catch(const std::exception&e) {std::cerr<<e.what();return 1;}
}

''')
    tool = (root / "cpp/tools/openocean_app_host").as_posix()
    (tmp_path / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.24)
project(ReceiptResultRegression LANGUAGES CXX)
find_package(OpenOceanSDK CONFIG REQUIRED)
add_executable(regression regression.cpp "{tool}/command_receipts.cpp" "{tool}/response_encoding.cpp")
target_include_directories(regression PRIVATE "{tool}")
target_compile_features(regression PRIVATE cxx_std_20)
target_link_libraries(regression PRIVATE OpenOceanSDK::application)
''')
    build = tmp_path / "build"
    subprocess.run(["cmake", "-S", str(tmp_path), "-B", str(build),
                    f"-DOpenOceanSDK_DIR={sdk}"], check=True, capture_output=True, timeout=60)
    subprocess.run(["cmake", "--build", str(build), "--target", "regression", "-j2"],
                   check=True, capture_output=True, timeout=120)
    subprocess.run([str(build / "regression"), str(tmp_path / "receipts")],
                   check=True, capture_output=True, timeout=10)


class CommandReceiptResultTests(unittest.TestCase):
    def test_large_receipt_results_survive_restart_and_reject_corruption(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            _run_receipt_regression(Path(temporary_directory))
