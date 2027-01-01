#include "../../src/engine/common/file_io.hpp"
#include <iostream>
#ifndef _WIN32
#include <fstream>
#include <sys/stat.h>

using namespace shfile;
static void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
int main() {
    // Root bypasses directory modes and cannot demonstrate the failure.
    if (::geteuid() == 0) return 77;
    auto root = native::temporary(fs::temp_directory_path());
    const auto dest = root / "published";
    fs::path abandoned;
    try {
        {
            Stage stage(dest);
            abandoned = stage.dir;
            stage.makeDirectory("parent");
            stage.makeDirectory("parent/child");
            auto file = stage.child("parent/child/member");
            Output output(file);
            const std::string bytes = "staged source";
            output.write(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
            stage.finishFile(output, file, 0444);
            require(stage.directoryMode("parent/child", 0000), "child chmod");
            require(stage.directoryMode("parent", 0555), "parent chmod");
            // Deterministic winner publication after stage creation; failure
            // must not change the existing competing tree.
            fs::create_directory(dest);
            std::ofstream(dest / "winner") << "untouched";
            bool rejected = false;
            try { stage.commit(stage.dir); }
            catch (const Error&) { rejected = true; }
            require(rejected, "publication overwrote destination");
        }
        require(!fs::exists(abandoned), "staging directory leaked on failure");
        std::ifstream winner(dest / "winner");
        std::string content;
        winner >> content;
        require(content == "untouched", "competing destination changed");
        require(!fs::exists(dest / "parent"), "partial tree published");

        const auto success = root / "successful";
        {
            Stage stage(success);
            stage.makeDirectory("parent");
            stage.makeDirectory("parent/child");
            require(stage.directoryMode("parent/child", 0500), "success child chmod");
            require(stage.directoryMode("parent", 0555), "success parent chmod");
            stage.commit(stage.dir);
        }
        struct stat st{};
        require(!::stat((success/"parent").c_str(), &st) && (st.st_mode&0777)==0555,
                "published parent chmod changed");
        require(!::stat((success/"parent/child").c_str(), &st) && (st.st_mode&0777)==0500,
                "published child chmod changed");
        ::chmod((success/"parent").c_str(), 0700);
        ::chmod((success/"parent/child").c_str(), 0700);
        fs::remove_all(root);
        std::cout << "PASS restrictive POSIX staged tree rollback and successful permissions\n";
        return 0;
    } catch (const std::exception& e) {
        // Restore permissions solely in this self-created test fixture before
        // deleting it, even when testing the known-broken implementation.
        if (!abandoned.empty()) {
            ::chmod((abandoned/"parent").c_str(), 0700);
            ::chmod((abandoned/"parent/child").c_str(), 0700);
        }
        ::chmod((root/"successful/parent").c_str(), 0700);
        ::chmod((root/"successful/parent/child").c_str(), 0700);
        native::removeStage(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#else
int main() { return 77; }
#endif
