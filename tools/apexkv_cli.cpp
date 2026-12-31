// Command-line access to a database directory.

#include <iostream>
#include <string>
#include <vector>

#include "apexkv/db.h"

namespace {

int Usage() {
  std::cerr << "usage: apexkv <dir> put <key> <value>\n"
               "       apexkv <dir> get <key>\n"
               "       apexkv <dir> delete <key>\n"
               "       apexkv <dir> flush\n"
               "       apexkv <dir> stats\n";
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args.size() < 2) return Usage();
  const std::string& command = args[1];
  const size_t operands = args.size() - 2;
  const bool valid = (command == "put" && operands == 2) || (command == "get" && operands == 1) ||
                     (command == "delete" && operands == 1) ||
                     (command == "flush" && operands == 0) ||
                     (command == "stats" && operands == 0);
  if (!valid) return Usage();

  apexkv::Options options;
  options.create_if_missing = command == "put";
  std::unique_ptr<apexkv::DB> db;
  apexkv::Status s = apexkv::DB::Open(args[0], options, &db);
  if (s.ok()) {
    if (command == "put") {
      s = db->Put(args[2], args[3]);
    } else if (command == "get") {
      std::string value;
      s = db->Get(args[2], &value);
      if (s.ok()) std::cout << value << "\n";
    } else if (command == "delete") {
      s = db->Delete(args[2]);
    } else if (command == "flush") {
      s = db->Flush();
    } else {
      const apexkv::Stats stats = db->GetStats();
      std::cout << "last sequence:    " << stats.last_sequence << "\n"
                << "memtable entries: " << stats.memtable_entries << "\n"
                << "SSTables:         " << stats.sstables << " (" << stats.sstable_bytes
                << " bytes)\n";
    }
  }
  if (!s.ok()) {
    std::cerr << s.ToString() << "\n";
    return 1;
  }
  return 0;
}
