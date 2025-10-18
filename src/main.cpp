#include <iostream>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
// To handle the CLI
#include <string_view>
// To hold files in memory
#include <vector>
// To compress and decompress blobs
#include <zlib.h>
// For SHA's handling
#include <stdexcept>
#include <openssl/sha.h>

namespace fs = std::filesystem;

struct CommandLine {
    std::string_view command;
    std::string_view option;
    std::string_view arg;
};

class GitObject {
    public:
        GitObject() {

        }

        void compress_file(const std::vector<unsigned char>& file) {
            z_stream zs{};
            if (deflateInit(&zs, Z_BEST_COMPRESSION) != Z_OK) {
                throw std::runtime_error("Error: deflateInit failed");
            }

            zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(file.data()));
            zs.avail_in = file.size();

            compressed_file.resize(compressBound(file.size()));

            zs.next_out = compressed_file.data();
            zs.avail_out = compressed_file.size();

            int ret = deflate(&zs, Z_FINISH);
            if (ret != Z_STREAM_END) {
                deflateEnd(&zs);
                throw std::runtime_error("Error: deflate failed");
            }

            compressed_file.resize(compressed_file.size() - zs.avail_out);
            deflateEnd(&zs);
        }

        std::vector<unsigned char> get_compressed_file() {
            return compressed_file;
        }

        void decompress_file(const std::vector<unsigned char>& compressed_file) {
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

                if (decompressed_file.size() < zs.total_out) {
                    decompressed_file.insert(decompressed_file.end(), temp, temp + (zs.total_out - decompressed_file.size()));
                }

                if (ret == Z_STREAM_ERROR || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR) {
                    inflateEnd(&zs);
                    throw std::runtime_error("Error: zlib decompression failed");
                }

            } while (ret != Z_STREAM_END);

            inflateEnd(&zs);
        }

        std::vector<unsigned char> get_decompressed_file() {
            return decompressed_file;
        }

    private:
        std::vector<unsigned char> decompressed_file;
        std::vector<unsigned char> compressed_file;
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
    } else if (cmd.command == "hash-object") {
        if (!(3 <= argc && argc <= 4)) {
            throw std::runtime_error("Usage: my-git-cpp hash-object [-w] <filename>");
        }

        if (argc == 3) {
            cmd.arg = argv[2];
        } else {
            cmd.option = argv[2];
            cmd.arg = argv[3];

            if (cmd.option != "-w") {
                throw std::runtime_error("Unknown option for hash-object: " + std::string(cmd.option));
            }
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

std::vector<unsigned char> git_blob_buffer(const std::vector<unsigned char>& content) {
    std::ostringstream header;
    header << "blob " << content.size() << '\0';
    std::string header_str = header.str();

    std::vector<unsigned char> full;
    full.reserve(header_str.size() + content.size());
    full.insert(full.end(), header_str.begin(), header_str.end());
    full.insert(full.end(), content.begin(), content.end());

    return full;
}

std::string sha1_hex(const std::vector<unsigned char>& data) {
    unsigned char hash[SHA_DIGEST_LENGTH];
    SHA1(data.data(), data.size(), hash);

    std::ostringstream out;
    for (unsigned char c : hash) {
        out << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c);
    }
    return out.str();
}

void write_git_object(const std::string& hash, const std::vector<unsigned char>& compressed_file) {
    fs::path git_dir = ".git/objects";
    fs::path object_dir = git_dir / hash.substr(0, 2);
    fs::path object_file = object_dir / hash.substr(2);

    fs::create_directories(object_dir);

    std::ofstream out(object_file, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        throw std::runtime_error("Error: cannot write object file: " + object_file.string());
    }

    out.write(reinterpret_cast<const char*>(compressed_file.data()), compressed_file.size());
    if (!out.good()) {
        throw std::runtime_error("Error: failed to write object data");
    }
    out.close();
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
        std::string blob{args.arg};
        GitObject git_blob{};
        fs::path blob_path = ".git/objects/" +  blob.substr(0, 2) + + "/" + blob.substr(2);

        // Open the file in binary mode
        auto compressed = read_file(blob_path);
        git_blob.decompress_file(compressed);
        auto decompressed = git_blob.get_decompressed_file();

        // Find the first '\0' — this separates header from data
        auto null_pos = std::find(decompressed.begin(), decompressed.end(), '\0');
        if (null_pos == decompressed.end()) {
            throw std::runtime_error("Error: invalid Git object format (no null terminator)");
        }

        auto content_start = null_pos + 1;
        std::size_t content_size = std::distance(content_start, decompressed.end());

        std::cout.write(reinterpret_cast<const char*>(&*content_start), content_size);
        std::cout.flush();
    } else if (args.command == "hash-object") {
        std::string file_path{args.arg};
        GitObject git_blob{};

        // Open the file in binary mode
        auto file_content = read_file(file_path);
        auto blob = git_blob_buffer(file_content);
        std::string hash = sha1_hex(blob);

        std::cout << hash << std::endl;

        if (args.option == "-w") {
            git_blob.compress_file(blob);
            auto compressed_file = git_blob.get_compressed_file();
            write_git_object(hash, compressed_file);
        }
    } else {
        std::cerr << "Unknown command " << args.command << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
