#include <iostream>
#include <filesystem>
#include <fstream>
#include <string>
// To handle the CLI
#include <string_view>
// To hold files in memory
#include <vector>
// To compress and decompress blobs
#include <zlib.h>

namespace fs = std::filesystem;

struct CommandLine {
    std::string_view command;
    std::string_view option;
    std::string_view arg;
};

// Parse the command line
CommandLine parse_args(int argc, char* argv[]) {
    if (argc < 2) {
        throw std::runtime_error("Usage: my-git-cpp <command> [options] [args]");
    }

    CommandLine cmd{};

    cmd.command = argv[1];

    if (cmd.command == "init") {
        if (argc != 2) {
            throw std::runtime_error("Usage: my-git-cpp init");
        }
    } else if (cmd.command == "cat-file") {
        if (argc != 4) {
            throw std::runtime_error("Usage: my-git-cpp cat-file -p <hash>");
        }

        cmd.option = argv[2];
        cmd.arg = argv[3];

        if (cmd.option != "-p") {
            throw std::runtime_error("Unknown option for cat-file: " + std::string(cmd.option));
        }
    } else {
        throw std::runtime_error("Unknown command: " + std::string(cmd.command));
    }

    return cmd;
}

std::vector<unsigned char> read_file(const fs::path& filepath, std::ios::openmode mode = std::ios::binary) {
    try {
        if (!fs::exists(filepath)) {
            throw std::runtime_error("Error: file does not exist: " + filepath.string());
        }
        if (!fs::is_regular_file(filepath)) {
            throw std::runtime_error("Error: path is not a regular file: " + filepath.string());
        }

        std::ifstream file(filepath, mode);
        if (!file.is_open()) {
            throw std::runtime_error("Error: failed to open file for reading: " + filepath.string());
        }

        // Gets total size of the file
        std::uintmax_t size = fs::file_size(filepath);

        // Allocate buffer to hold the entire file
        std::vector<unsigned char> buffer(size);

        file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size));
        if (file.gcount() != static_cast<std::streamsize>(size)) {
            throw std::runtime_error("Error: incomplete read from file: " + filepath.string());
        }

        return buffer;
    } catch (const fs::filesystem_error& e) {
        throw std::runtime_error(
            "Filesystem error while opening '" + filepath.string() +
            "': " + e.what());
    }
}

std::vector<unsigned char> decompress_file(const std::vector<unsigned char>& compressed_file) {
    z_stream zs{};

    zs.next_in = const_cast<Bytef*>(compressed_file.data());
    zs.avail_in = compressed_file.size();

    if (inflateInit(&zs) != Z_OK) {
        throw std::runtime_error("Error: inflateInit failed");
    }

    std::vector<unsigned char> output;
    unsigned char temp[8192];  // 8 KB chunk buffer

    int ret;
    do {
        zs.next_out = temp;
        zs.avail_out = sizeof(temp);

        ret = inflate(&zs, 0);

        if (output.size() < zs.total_out) {
            output.insert(output.end(), temp, temp + (zs.total_out - output.size()));
        }

        if (ret == Z_STREAM_ERROR || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR) {
            inflateEnd(&zs);
            throw std::runtime_error("Error: zlib decompression failed");
        }

    } while (ret != Z_STREAM_END);

    inflateEnd(&zs);
    return output;
}

int main(int argc, char *argv[])
{
    // Flush after every std::cout / std::cerr
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;

    // You can use print statements as follows for debugging, they'll be visible when running tests.
    std::cerr << "Logs from your program will appear here!\n";

    CommandLine args = parse_args(argc, argv);

    if (args.command == "init") {
        try {
            fs::create_directory(".git");
            fs::create_directory(".git/objects");
            fs::create_directory(".git/refs");

            std::ofstream headFile(".git/HEAD");
            if (headFile.is_open()) {
                headFile << "ref: refs/heads/main\n";
                headFile.close();
            } else {
                std::cerr << "Failed to create .git/HEAD file.\n";
                return EXIT_FAILURE;
            }

            std::cout << "Initialized git directory\n";
        } catch (const fs::filesystem_error& e) {
            std::cerr << e.what() << '\n';
            return EXIT_FAILURE;
        }
    } else if (args.command == "cat-file" && args.option == "-p") {
        // Get the blob
        std::string blob = argv[3];
        fs::path blob_path = ".git/objects/" +  blob.substr(0, 2) + + "/" + blob.substr(2);

        // Open the file in binary mode
        auto compressed = read_file(blob_path);
        auto decompressed = decompress_file(compressed);

        // Find the first '\0' — this separates header from data
        auto null_pos = std::find(decompressed.begin(), decompressed.end(), '\0');
        if (null_pos == decompressed.end()) {
            throw std::runtime_error("Error: invalid Git object format (no null terminator)");
        }

        auto content_start = null_pos + 1;
        std::size_t content_size = std::distance(content_start, decompressed.end());

        std::cout.write(reinterpret_cast<const char*>(&*content_start), content_size);
        std::cout.flush();
    } else {
        std::cerr << "Unknown command " << args.command << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
