// leveldb benchmark driver: put/get workload against the built libleveldb.a.
// Compiled UNOBFUSCATED; only the linked library variant differs between runs.
#include <cstdio>
#include <cstdlib>
#include <string>
#include "leveldb/db.h"

int main(int argc, char **argv) {
  int n = 5000;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a.rfind("--n=", 0) == 0) n = atoi(a.c_str() + 4);
  }
  leveldb::DB *db;
  leveldb::Options opts;
  opts.create_if_missing = true;
  if (!leveldb::DB::Open(opts, "/tmp/fs_leveldb_bench", &db).ok()) return 1;
  leveldb::WriteOptions wo;
  leveldb::ReadOptions ro;
  char key[64], val[64];
  for (int i = 0; i < n; i++) {
    snprintf(key, sizeof(key), "key_%08d", i);
    snprintf(val, sizeof(val), "value_%08d_abcdefghijklmnopqrstuvwxyz", i);
    if (!db->Put(wo, key, val).ok()) return 2;
  }
  std::string out;
  for (int i = 0; i < n; i++) {
    snprintf(key, sizeof(key), "key_%08d", (i * 7919) % n);
    if (!db->Get(ro, key, &out).ok()) return 3;
  }
  delete db;
  system("rm -rf /tmp/fs_leveldb_bench");
  return 0;
}
