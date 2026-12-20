#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "core/hotfix.hpp"

namespace {

std::filesystem::path makeTempDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("osp-hotfix-" + name);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeFile(const std::filesystem::path& path, const std::string& content)
{
    std::ofstream out(path, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

} // namespace

TEST_CASE("hotfix: supported extensions are exactly .msu / .cab / .exe")
{
    CHECK(osp::hotfix::isSupportedPackage("a.msu"));
    CHECK(osp::hotfix::isSupportedPackage("A.CAB"));
    CHECK(osp::hotfix::isSupportedPackage("setup.exe"));
    CHECK_FALSE(osp::hotfix::isSupportedPackage("readme.txt"));
    CHECK_FALSE(osp::hotfix::isSupportedPackage(".exe"));
    CHECK(osp::hotfix::supportedExtensions().size() == 3);
}

TEST_CASE("hotfix: scan reads only the top directory and sorts by name")
{
    const std::filesystem::path dir = makeTempDir("scan");
    writeFile(dir / "b.CAB", "cab");
    writeFile(dir / "a.msu", "msu");
    writeFile(dir / "c.exe", "exe");
    writeFile(dir / "ignore.txt", "txt");
    std::filesystem::create_directories(dir / "sub");
    writeFile(dir / "sub" / "nested.msu", "nested");

    const osp::hotfix::ScanResult result = osp::hotfix::scanDirectory(dir.string());
    REQUIRE(result.ok);
    REQUIRE(result.packages.size() == 3);
    CHECK(result.packages[0].name == "a.msu");
    CHECK(result.packages[0].extension == ".msu");
    CHECK(result.packages[0].size == 3);
    CHECK(result.packages[1].name == "b.CAB");
    CHECK(result.packages[1].extension == ".cab");
    CHECK(result.packages[2].name == "c.exe");
    CHECK(result.packages[2].extension == ".exe");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("hotfix: missing directory fails loudly")
{
    const osp::hotfix::ScanResult result =
        osp::hotfix::scanDirectory("Z:\\definitely-does-not-exist-osp-hotfix");
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("不存在") != std::string::npos);
}

TEST_CASE("hotfix: DISM command lines follow SC's online/offline forms")
{
    const std::string online =
        osp::hotfix::addPackageCommandLine("C:\\Windows\\System32\\Dism\\dism.exe", "", "C:\\p\\a.msu");
    CHECK(
        online ==
        "\"C:\\Windows\\System32\\Dism\\dism.exe\" /online /add-package /packagepath:\"C:\\p\\a.msu\""
    );

    const std::string offline = osp::hotfix::addPackageCommandLine("dism.exe", "W:\\mount\\", "D:\\p\\b.cab");
    CHECK(offline == "\"dism.exe\" /image:\"W:\\mount\" /add-package /packagepath:\"D:\\p\\b.cab\"");

    const std::vector<std::string> restarts = osp::hotfix::restartCommandLines();
    REQUIRE(restarts.size() == 2);
    CHECK(restarts[0].find("shutdown /r /t 0") != std::string::npos);
    CHECK(restarts[1].find("pecmd.exe shut r") != std::string::npos);
}

TEST_CASE("hotfix: plan pairs packages with commands and warns on empty dir")
{
    const std::filesystem::path dir = makeTempDir("plan");
    writeFile(dir / "a.msu", "msu");
    writeFile(dir / "b.cab", "cab");

    const osp::hotfix::Plan plan = osp::hotfix::build(dir.string(), "");
    REQUIRE(plan.ok);
    CHECK(plan.online);
    REQUIRE(plan.packages.size() == 2);
    REQUIRE(plan.commands.size() == 2);
    CHECK(plan.commands[0].find("/online /add-package /packagepath:") != std::string::npos);
    CHECK(plan.commands[0].find("a.msu") != std::string::npos);
    CHECK(plan.commands[1].find("b.cab") != std::string::npos);
    CHECK(osp::hotfix::dryRunReport(plan).find("2 个补丁") != std::string::npos);

    const std::filesystem::path empty = makeTempDir("empty");
    const osp::hotfix::Plan emptyPlan = osp::hotfix::build(empty.string(), "");
    REQUIRE(emptyPlan.ok);
    CHECK(emptyPlan.packages.empty());
    REQUIRE(emptyPlan.warnings.size() == 1);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(empty, ec);
}
