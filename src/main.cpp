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
// For the format method
#include <fmt/core.h>
// For sorting tree
#include <algorithm>
// For commit timestamp
#include <chrono>
#include <format>

namespace fs = std::filesystem;

struct CommandLine {
    std::string_view command;
    std::string_view option;
    std::string_view arg;
    std::string_view msg;
};

class GitObject {
    public:
        GitObject() {}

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

        std::vector<unsigned char> git_blob_buffer(std::string obj_type, const std::vector<unsigned char>& content) {
            std::ostringstream header;
            header << obj_type << " " << content.size() << '\0';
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

    private:
        std::vector<unsigned char> decompressed_file;
        std::vector<unsigned char> compressed_file;
};

class GitBlob : public GitObject {
    public:
        GitBlob() {}

        std::string create_blob_from_file(fs::path file_path, bool write_to_file = true) {
            auto file_content = read_file(file_path);
            auto blob = git_blob_buffer("blob", file_content);
            std::string hash = sha1_hex(blob);

            if (write_to_file) {
                compress_file(blob);
                auto compressed_file = get_compressed_file();
                write_git_object(hash, compressed_file);
            }

            return hash;
        }
};

class GitTree : public GitObject {
    public:
        GitTree() {}

        struct TreeEntry {
            std::string mode;
            std::string name;
            std::string sha; // 40-char hex representation
        };

        void parse_tree(std::vector<unsigned char>& data) {
            size_t pos{0};

            // Skip the header "tree <size>\0"
            while (pos < data.size() && data[pos] != '\0') pos++;
            // Skip the null char as well
            pos++;

            // Parse each line as a tree entry
            while (pos < data.size()) {
                TreeEntry entry;

                // Get mode
                size_t mode_end{pos};
                while (mode_end < data.size() && data[mode_end] != ' ') mode_end++;

                entry.mode = std::string(data.begin() + pos, data.begin() + mode_end);
                // Skip space
                pos = mode_end + 1;

                // Get name
                size_t name_end{pos};
                while (name_end < data.size() && data[name_end] != '\0') name_end++;

                entry.name = std::string(data.begin() + pos, data.begin() + name_end);

                // Skip \0
                pos = name_end + 1;

                // Get SHA (20 bytes)
                if (pos + 20 - 1 > data.size()) {
                    throw std::runtime_error("Unexpected end of tree data - doesn't contain the sha");
                }
                entry.sha.reserve(40);
                for (size_t i = 0; i < 20; i++) {
                    entry.sha += fmt::format("{:02x}", data[pos + i]);
                }
                pos += 20;

                // Move it so compiler can get rid of entry
                entries.push_back(std::move(entry));
            }
        }

        void print_tree(bool name_only) {
            for (const auto& entry : entries) {
                if (name_only) {
                    std::cout << entry.name << std::endl;
                } else {
                    std::string entry_type = (entry.mode == "040000") ? "tree" : "blob";
                    std::cout << std::setw(6) << entry.mode << " " << entry_type << " " << entry.sha << "\t" << entry.name << std::endl;
                }
            }
        }

        std::string create_tree(std::string path = "") {
            std::vector<TreeEntry> local_tree;

            try {
                for (auto const& entry : std::filesystem::directory_iterator{path}) {
                    if (entry.is_directory() && entry.path().filename() == ".git") continue;

                    TreeEntry tree_entry;
                    tree_entry.name = entry.path().filename();

                    if (entry.is_directory()) {
                        auto subtree_sha = create_tree(entry.path());

                        tree_entry.mode = "40000";
                        tree_entry.sha = subtree_sha;
                    } else {
                        // Create blob object
                        GitBlob git_blob{};
                        auto blob_sha = git_blob.create_blob_from_file(entry.path());

                        tree_entry.mode = "100644";
                        tree_entry.sha = blob_sha;
                    }
                    local_tree.push_back(std::move(tree_entry));
                }
            } catch (const fs::filesystem_error& e) {
                std::cerr << "Filesystem error: " << e.what() << std::endl;
            } catch (const std::exception& e) {
                std::cerr << "Error: " << e.what() << std::endl;
            }

            // Git sorts entries by name byte order (same as strcmp)
            std::sort(local_tree.begin(), local_tree.end(),
                    [](const TreeEntry& a, const TreeEntry& b) { return a.name < b.name; });

            // Cache the result
            entries = local_tree;

            // Create tree object
            return create_blob_from_tree(local_tree);
        }
    private:
        std::vector<TreeEntry> entries;

        std::string create_blob_from_tree(std::vector<TreeEntry> entries) {
            std::string content{};

            for (const auto& entry : entries) {
                // mode + space + name + null terminator
                content += entry.mode + " " + entry.name;
                content.push_back('\0');

                // append SHA as 20 raw bytes (binary)
                std::string sha_bin;
                for (size_t i = 0; i < 40; i += 2) {
                    std::string byte_str = entry.sha.substr(i, 2);
                    unsigned char byte = static_cast<unsigned char>(std::stoi(byte_str, nullptr, 16));
                    sha_bin.push_back(byte);
                }
                content += sha_bin;
            }

            std::vector<unsigned char> file_content(content.begin(), content.end());
            auto blob = git_blob_buffer("tree", file_content);
            std::string hash = sha1_hex(blob);

            compress_file(blob);
            write_git_object(hash, get_compressed_file());

            return hash;
        }

};

class GitCommit : public GitObject {
    public:
        GitCommit() {}

        std::string make_author_time()
        {
            using namespace std::chrono;
            auto now = system_clock::now();
            std::time_t timestamp = system_clock::to_time_t(now);

            std::tm local_tm = *std::localtime(&timestamp);
            std::tm utc_tm   = *std::gmtime(&timestamp);
            int utc_offset_sec = static_cast<int>(std::difftime(std::mktime(&local_tm), std::mktime(&utc_tm)));

            int hours = std::abs(utc_offset_sec) / 3600;
            int mins  = (std::abs(utc_offset_sec) % 3600) / 60;
            char sign = utc_offset_sec >= 0 ? '+' : '-';

            return std::format("{} {}{:02}{:02}", timestamp, sign, hours, mins);
        }

        std::string make_commit_msg(const std::string& commit_sha,
                                    const std::string& parent_sha,
                                    const std::string& commit_msg) {
            const std::string author = "Francisco Mendes <email@git.com>";
            const std::string author_time = make_author_time();

            std::string parent_line;
            if (!parent_sha.empty())
                parent_line = std::format("parent {}\n", parent_sha);

            return std::format(
                "tree {}\n"
                "{}"
                "author {} {}\n"
                "committer {} {}\n"
                "\n"
                "{}\n",
                commit_sha,
                parent_line,
                author, author_time,
                author, author_time,
                commit_msg
            );
        }

        std::string make_commit(const std::string& commit_sha,
                                    const std::string& parent_sha,
                                    const std::string& commit_msg) {
            std::string commit{make_commit_msg(commit_sha, parent_sha, commit_msg)};

            std::vector<unsigned char> file_content(commit.begin(), commit.end());
            auto blob = git_blob_buffer("commit", file_content);
            std::string hash = sha1_hex(blob);

            compress_file(blob);
            write_git_object(hash, get_compressed_file());

            return hash;
        }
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
    } else if (cmd.command == "ls-tree") {
        if (!(3 <= argc && argc <= 4)) {
            throw std::runtime_error("Usage: my-git-cpp ls-tree [--name-only] <tree_sha>");
        }

        if (argc == 3) {
            cmd.arg = argv[2];
        } else {
            cmd.option = argv[2];
            cmd.arg = argv[3];

            if (cmd.option != "--name-only") {
                throw std::runtime_error("Unknown option for ls-tree: " + std::string(cmd.option));
            }
        }
    } else if (cmd.command == "write-tree") {
        if (argc != 2) {
            throw std::runtime_error("Usage: my-git-cpp write-tree");
        }
    } else if (cmd.command == "commit-tree") {
        if (argc != 7) {
            throw std::runtime_error("Usage: my-git-cpp commit-tree <tree_sha> -p <commit_sha> -m <message>");
        }

        std::string arg_checker;
        arg_checker = argv[3];
        if (arg_checker != "-p") {
            throw std::runtime_error("Unknown option for commit-tree: " + std::string(cmd.option));
        }

        arg_checker = argv[5];
        if (arg_checker != "-m") {
            throw std::runtime_error("Unknown option for commit-tree: " + std::string(cmd.option));
        }

        cmd.option = argv[2];
        cmd.arg = argv[4];
        cmd.msg = argv[6];
    } else {
        throw std::runtime_error("Unknown command: " + std::string(cmd.command));
    }

    return cmd;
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
        GitObject git_blob{};
        std::string blob{args.arg};
        fs::path blob_path = ".git/objects/" +  blob.substr(0, 2) + + "/" + blob.substr(2);

        // Open the file in binary mode
        auto compressed = git_blob.read_file(blob_path);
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
        GitBlob git_blob{};
        std::string file_path{args.arg};

        // Open the file in binary mode
        auto hash = git_blob.create_blob_from_file(file_path, (args.option == "-w"));

        std::cout << hash << std::endl;
    } else if (args.command == "ls-tree") {
        GitTree git_tree{};
        std::string tree{args.arg};
        fs::path tree_path = ".git/objects/" +  tree.substr(0, 2) + + "/" + tree.substr(2);

        // Open the file in binary mode
        auto compressed = git_tree.read_file(tree_path);
        // Decompress file
        git_tree.decompress_file(compressed);
        auto decompressed = git_tree.get_decompressed_file();

        git_tree.parse_tree(decompressed);
        git_tree.print_tree(args.option == "--name-only");
    } else if (args.command == "write-tree") {
        GitTree git_tree{};

        auto sha = git_tree.create_tree(".");
        std::cout << sha << std::endl;
    } else if (args.command == "commit-tree") {
        std::string commit_sha{args.option};
        std::string parent_sha{args.arg};
        std::string commit_msg{args.msg};

        GitCommit git_commit{};

        auto sha = git_commit.make_commit(commit_sha, parent_sha, commit_msg);
        std::cout << sha << std::endl;
    } else {
        std::cerr << "Unknown command " << args.command << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
