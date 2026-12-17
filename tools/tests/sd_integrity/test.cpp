#include <SD.h>
#include "utility/SdLock.h"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
  printf("SD failure at %d: %s\n", __LINE__, #expr); return false; \
} } while (0)

// Only the first sectors of each FAT16 card are needed by these small files.
static const unsigned sectors = 100, rootBlock = 65, subdirBlock = 69, fileBlock = 70;
static cache_t cards[2][sectors];
static unsigned active, reads, writes;
static bool locked, failInit;
static int failBlock, failRead;

namespace SDLib { namespace detail {
bool lockFileSystem() {
  if (locked) return false;
  locked = true;
  return true;
}
void unlockFileSystem() { locked = false; }
} }

uint8_t Sd2Card::init(uint8_t, uint8_t) { return !failInit; }
void Sd2Card::end() {}
uint8_t Sd2Card::setSpiClock(uint32_t) { return 1; }
uint8_t Sd2Card::isBusy() { return 0; }
uint8_t Sd2Card::readBlock(uint32_t block, uint8_t *dst) {
  return readData(block, 0, 512, dst);
}
uint8_t Sd2Card::readData(uint32_t block, uint16_t off, uint16_t n, uint8_t *dst) {
  if (block >= sectors || off + n > 512 || int(block) == failRead) return 0;
  ++reads;
  memcpy(dst, cards[active][block].data + off, n);
  return 1;
}
uint8_t Sd2Card::writeBlock(uint32_t block, const uint8_t *src, uint8_t) {
  ++writes;
  if (block >= sectors || int(block) == failBlock) return 0;
  memcpy(cards[active][block].data, src, 512);
  return 1;
}

static void prepare() {
  SD.end();
  active = reads = writes = 0;
  failInit = false;
  failBlock = failRead = -1;
  memset(cards, 0, sizeof(cards));
  for (int i = 0; i < 2; ++i) {
    cache_t *d = cards[i];
    bpb_t &bpb = d[0].fbs.bpb;
    bpb.bytesPerSector = 512;
    bpb.sectorsPerCluster = bpb.reservedSectorCount = 1;
    bpb.fatCount = 2;
    bpb.sectorsPerFat16 = 32;
    bpb.totalSectors16 = 8192;
    bpb.rootDirEntryCount = 64;
    d[0].data[510] = 0x55;
    d[0].data[511] = 0xaa;
    d[1].fat16[0] = 0xfff8;
    d[1].fat16[1] = d[1].fat16[2] = d[1].fat16[3] = 0xffff;
    d[33] = d[1];
    dir_t *root = d[rootBlock].dir;
    memcpy(root[0].name, "ABCDEFGHXYZ", 11);
    root[0].attributes = DIR_ATT_DIRECTORY;
    root[0].firstClusterLow = 2;
    memcpy(root[1].name, "BIG     BIN", 11);
    root[1].attributes = DIR_ATT_ARCHIVE;
    root[1].firstClusterLow = 3;
    root[1].fileSize = 512;
    memset(d[fileBlock].data, 'A' + i, 512);
    dir_t *sub = d[subdirBlock].dir;
    memcpy(sub[0].name, ".          ", 11);
    sub[0].attributes = DIR_ATT_DIRECTORY;
    sub[0].firstClusterLow = 2;
    memcpy(sub[1].name, "..         ", 11);
    sub[1].attributes = DIR_ATT_DIRECTORY;
    memcpy(sub[2].name, "A       TXT", 11);
    sub[2].attributes = DIR_ATT_ARCHIVE;
  }
}

static bool bootSector() {
  prepare();
  CHECK(SD.begin(SS));
  SD.end();
  active = 1;
  memset(&cards[1][0], 0, 512);
  reads = 0;
  CHECK(!SD.begin(SS));
  CHECK(reads && !SD.exists("/") && !SD.open("BIG.BIN"));
  cards[1][0] = cards[0][0];
  CHECK(SD.begin(SS));
  return true;
}

static bool fat32Root() {
  prepare();
  bpb_t &bpb = cards[0][0].fbs.bpb;
  bpb.totalSectors16 = bpb.rootDirEntryCount = bpb.sectorsPerFat16 = 0;
  bpb.totalSectors32 = 70000;
  bpb.sectorsPerFat32 = 600;
  bpb.fat32RootCluster = 2;
  cards[0][1].fat32[2] = 0x0fffffff;
  failRead = 1;
  CHECK(!SD.begin(SS) && !SD.exists("/") && !SD.open("/"));
  failRead = -1;
  CHECK(SD.begin(SS));
  File root = SD.open("/");
  CHECK(root && root.isDirectory());
  root.close();
  return true;
}

static bool failedMirror() {
  prepare();
  CHECK(SD.begin(SS));
  File file = SD.open("ABCDEFGH.XYZ/A.TXT", FILE_WRITE);
  failBlock = 33; // First FAT update succeeds, its mirror fails.
  CHECK(file && file.write('Z') == 0 && file.getWriteError());
  CHECK(cards[0][1].fat16[4] && !cards[0][33].fat16[4]);
  active = 1;
  failBlock = -1;
  writes = 0;
  SD.end();
  CHECK(SD.begin(SS));
  file.close();
  CHECK(!writes && !cards[1][1].fat16[4] && !cards[1][33].fat16[4]);
  return true;
}

static bool failedWrite() {
  prepare();
  CHECK(SD.begin(SS));
  File file = SD.open("BIG.BIN", O_READ | O_WRITE);
  CHECK(file && file.write('Z') == 1);
  failBlock = fileBlock;
  file.flush();
  int flushError = file.getWriteError();
  file.clearWriteError();
  file.close();
  SD.end();
  active = 1;
  writes = 0;
  failBlock = -1;
  CHECK(SD.begin(SS));
  CHECK(writes == 0 && cards[1][fileBlock].data[0] == 'B');
  CHECK(flushError && file.getWriteError());
  return true;
}

static bool retryFlush() {
  prepare();
  CHECK(SD.begin(SS));
  File file = SD.open("BIG.BIN", O_READ | O_WRITE);
  CHECK(file && file.write('Y') == 1);
  failBlock = fileBlock;
  file.flush();
  CHECK(file.getWriteError() && cards[0][fileBlock].data[0] == 'A');
  file.clearWriteError();
  failBlock = -1;
  file.flush();
  file.close();
  CHECK(!file.getWriteError() && cards[0][fileBlock].data[0] == 'Y');
  return true;
}

static bool switchCard() {
  prepare();
  CHECK(SD.begin(SS));
  File old = SD.open("BIG.BIN", O_READ | O_WRITE);
  CHECK(old && old.write('Z') == 1);
  active = 1;
  writes = 0;
  CHECK(SD.begin(4000000UL, SS));
  CHECK(!old && !old.available() && !old.seek(0) && old.read() == -1);
  CHECK(!old.write('X') && old.getWriteError());
  old.flush();
  old.close();
  CHECK(!writes && cards[1][fileBlock].data[0] == 'B');
  File fresh = SD.open("BIG.BIN", O_READ | O_WRITE);
  CHECK(fresh && fresh.read() == 'B' && fresh.write('C') == 1);
  fresh.flush();
  fresh.close();
  CHECK(!fresh.getWriteError() && cards[1][fileBlock].data[1] == 'C');
  File dir = SD.open("/");
  CHECK(dir && dir.isDirectory());
  failInit = true;
  CHECK(!SD.begin(SCK, MISO, MOSI, SS));
  CHECK(!dir && !dir.openNextFile() && !SD.open("/"));
  dir.close();
  failInit = false;
  CHECK(SD.begin(SCK, MISO, MOSI, SS));
  CHECK(SD.exists("BIG.BIN"));
  return true;
}

static bool paths() {
  prepare();
  CHECK(SD.begin(SS));
  const char *real = "/ABCDEFGH.XYZ/A.TXT";
  const char *alias = "ABCDEFGH.XYZA.TXT";
  CHECK(SD.exists(real));
  CHECK(!SD.remove(alias));
  CHECK(SD.exists(real) && !SD.exists(alias));
  char veryLong[301];
  memset(veryLong, 'x', 300);
  veryLong[300] = 0;
  const char *invalid[] = {alias, nullptr, "", "NEW/123456789", "NEW/FILE.ABCD",
                           "NEW/.TXT", "NEW/A.", "NEW/A.B.C", "NEW/A:B",
                           "NEW/a b", "NEW/../A", veryLong};
  writes = 0;
  for (const char *name : invalid) {
    CHECK(!SD.exists(name) && !SD.open(name, FILE_WRITE));
    CHECK(!SD.mkdir(name) && !SD.rmdir(name) && !SD.remove(name));
  }
  CHECK(!writes && !SD.exists("NEW") && SD.exists(real));
  CHECK(SD.exists("/") && !SD.remove("/") && !SD.rmdir("/") && !SD.mkdir("/"));
  CHECK(!SD.mkdir("BIG.BIN") && !SD.open("BIG.BIN/child", FILE_WRITE));
  CHECK(!SD.exists("BIG.BIN/") && !SD.remove("BIG.BIN//") && SD.exists("BIG.BIN"));
  CHECK(SD.exists("ABCDEFGH.XYZ//"));
  File dir = SD.open("//abcdefgh.xyz//");
  CHECK(dir && dir.isDirectory());
  dir.close();
  CHECK(SD.mkdir("NEW//child/"));
  File test = SD.open("/new/child/12345678.abc", FILE_WRITE);
  CHECK(test && test.write('W') == 1);
  test.close();
  CHECK(!test.getWriteError());
  CHECK(SD.remove("new/child/12345678.ABC"));
  CHECK(SD.rmdir("NEW/child") && SD.rmdir("NEW"));
  CHECK(SD.remove(real) && !SD.exists(real));
  // Total path offsets can exceed 255 even when every component is valid.
  char deep[300] = {};
  for (unsigned i = 0; i < 20; ++i) strcat(deep, "12345678.ABC/");
  CHECK(SD.mkdir(deep));
  strcat(deep, "FILE.TXT");
  File nested = SD.open(deep, FILE_WRITE);
  CHECK(nested);
  nested.close();
  CHECK(SD.exists(deep) && SD.remove(deep));
  return true;
}

int main() {
  bool ok = bootSector();
  ok &= fat32Root();
  ok &= failedMirror();
  ok &= failedWrite();
  ok &= retryFlush();
  ok &= switchCard();
  ok &= paths();
  SD.end();
  if (!ok) return 1;
  puts("SD integrity tests passed");
  return 0;
}
