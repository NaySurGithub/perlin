#include <filesystem>
#include <iostream>

#include <miniz.h>

#include "client/systems/resources/ClientAssets.hpp"
#include "client/systems/resources/TextureLoader.hpp"

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cout << "usage: clientassets_selftest <jar> <data dir>" << std::endl;
        return 2;
    }
    const bool ok = perlin::clientassets::BuildFromJar(argv[1], argv[2]);
    const bool ready = perlin::clientassets::Ready(argv[2]);
    std::cout << "build=" << ok << " ready=" << ready << std::endl;
    if (!ok || !ready)
        return 1;

    mz_zip_archive jar{};
    if (!mz_zip_reader_init_file(&jar, argv[1], 0))
        return 1;
    size_t size = 0;
    void* bytes = mz_zip_reader_extract_file_to_heap(
        &jar, "assets/minecraft/textures/item/spyglass_model.png", &size, 0);
    perlin::Texture expected;
    const bool decoded = bytes &&
        perlin::LoadTextureMemory(static_cast<const unsigned char*>(bytes), size, expected);
    mz_free(bytes);
    mz_zip_reader_end(&jar);

    const auto modelPath = std::filesystem::path(perlin::clientassets::Directory(argv[2])) / "spyglass_model.png";
    perlin::Texture actual;
    if (!decoded || !perlin::LoadTexture(modelPath.string(), actual) ||
        actual.width != expected.width || actual.height != expected.height || actual.pixels != expected.pixels) {
        std::cerr << "Held spyglass texture differs from the Java model texture\n";
        return 1;
    }
    return 0;
}
