// mosaic-aot: genera un'immagine AOT per un guest ARM64.
// Uso: mosaic-aot <guest-executable> <output.aot>
#include <iostream>
#include <string>
#include <vector>

#include <mosaic/aot/AOTImage.h>

using namespace mosaic;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Uso: mosaic-aot <guest-executable> <output.aot>\n"
                     "Genera l'immagine AOT (pre-riposizionata) del guest ARM64.\n";
        return 64;
    }
    aot::AOTImageBuilder builder;
    std::vector<aot::AOTSegmentDescriptor> segments;
    core::Status status = builder.build(argv[1], argv[2], segments);
    if (!status) {
        std::cerr << "mosaic-aot: " << status.message << '\n';
        return 1;
    }
    std::cout << "AOT scritto: " << argv[2] << " (" << segments.size() << " segmenti)\n";
    return 0;
}
