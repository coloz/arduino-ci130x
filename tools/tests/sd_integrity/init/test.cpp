#include <SD.h>
#include <SPI.h>
#include <PeripheralManager.h>
#include "utility/SdLock.h"
#include <stdio.h>

SPIStub SPI;
PinManager PeripheralManager;
namespace SDLib { namespace detail {
bool lockFileSystem() { return true; }
void unlockFileSystem() {}
} }

#define CHECK(expr) do { if (!(expr)) { \
  printf("SD init failure at %d: %s (code=%u data=%u)\n", __LINE__, #expr, \
         unsigned(SD.cardErrorCode()), unsigned(SD.cardErrorData())); return 1; \
} } while (0)

int main() {
  for (unsigned i = 0; i < 3; ++i) {
    SPI.busy = false;
    const unsigned before = PeripheralManager.releases;
    bool mounted = i == 0 ? SD.begin() :
                   i == 1 ? SD.begin(4000000UL, SS) : SD.begin(SCK, MISO, MOSI, SS);
    CHECK(!mounted && SD.cardErrorCode() == SD_CARD_ERROR_CMD0);
    CHECK(SD.cardErrorData() == 0xff);
    CHECK(SPI.pinSCK() == -1 && SPI.depth == 0);
    CHECK(PeripheralManager.releases == before + 1);

    // A second attempt may fail before CMD0. Do not report the stale 0xff.
    SPI.busy = true;
    CHECK(!(i == 2 ? SD.begin(SCK, MISO, MOSI, SS) : SD.begin()));
    CHECK(SD.cardErrorCode() == SD_CARD_ERROR_SPI_INIT && SD.cardErrorData() == 0);
    CHECK(SPI.pinSCK() == -1 && SPI.depth == 0);
  }
  puts("SD init diagnostics passed");
  return 0;
}
