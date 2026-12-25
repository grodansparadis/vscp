// Unit tests for CBootDevice_VSCP (the VSCP bootloader uploader used by
// VSCP Works) against a simulated Level I node behind a client.
//
// The node answers the standard register read done by deviceInit and
// runs the node side of the VSCP bootloader protocol (CLASS1.PROTOCOL):
// ENTER BOOT LOADER, START BLOCK, BLOCK DATA chunks, PROGRAM BLOCK and
// ACTIVATE NEW IMAGE. It computes its CRCs with its own bitwise
// CRC-CCITT, so the uploader's activation CRC is checked independently.

#include <gtest/gtest.h>

#include <crc.h>
#include <guid.h>
#include <vscp-bootdevice-vscp.h>
#include <vscp-class.h>
#include <vscp-client-base.h>
#include <vscp-type.h>
#include <vscp.h>

#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace {

const uint8_t NICKNAME   = 0x2A;
const uint8_t OTHER_NICK = 0x33;
const uint32_t BLOCKSIZE = 256;
const uint32_t NBLOCKS   = 64;

// The node's GUID. Its last byte is not the nickname: a Level I node
// sends with its nickname, so the uploader must match on that.
const uint8_t NODE_GUID[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE,
                                0x02, 0x76, 0x85, 0xE3, 0x37, 0x76, 0x00, 0x99 };

uint16_t
crc_ccitt(const uint8_t *p, size_t len)
{
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= (uint16_t) (p[i] << 8);
    for (int b = 0; b < 8; b++) {
      crc = (crc & 0x8000) ? (uint16_t) ((crc << 1) ^ 0x1021) : (uint16_t) (crc << 1);
    }
  }
  return crc;
}

class FakeBootNode : public CVscpClient {
public:
  // Behaviour switches
  int ignoreEnter          = 0;     // ENTERs to drop (the app resets into its loader)
  bool silent              = false; // Never answer ENTER
  bool nackEnter           = false;
  bool nackProgram         = false;
  bool corruptActivation   = false; // Node's own sum differs: ACTIVATE is refused
  int dropActivateAck      = 0;     // ACTIVATE ACKs lost (the image is committed)
  bool otherNodeAnswers    = false; // Another node ACKs first

  // State
  std::map<uint8_t, uint8_t> regs;
  std::vector<vscpEventEx> sent; // Everything the uploader sent
  std::vector<uint8_t> flash;    // Programmed image
  bool inBoot     = false;
  bool activated  = false;
  int enterSeen   = 0;
  int activateSeen = 0;

  FakeBootNode()
  {
    for (int i = 0; i < 16; i++) {
      regs[0xD0 + i] = NODE_GUID[i];
    }
    regs[0x97] = VSCP_BOOTLOADER_VSCP;
  }

  int connect(void) override { return VSCP_ERROR_SUCCESS; }
  int disconnect(void) override { return VSCP_ERROR_SUCCESS; }
  bool isConnected(void) override { return true; }
  int send(vscpEvent & /*ev*/) override { return VSCP_ERROR_NOT_SUPPORTED; }
  int send(canalMsg & /*msg*/) override { return VSCP_ERROR_NOT_SUPPORTED; }
  int receive(vscpEvent & /*ev*/) override { return VSCP_ERROR_NOT_SUPPORTED; }
  int receiveBlocking(vscpEvent & /*ev*/, long /*timeout*/) override { return VSCP_ERROR_NOT_SUPPORTED; }
  int receiveBlocking(vscpEventEx &ex, long /*timeout*/) override { return receive(ex); }
  int receive(canalMsg & /*msg*/) override { return VSCP_ERROR_NOT_SUPPORTED; }
  int receiveBlocking(canalMsg & /*msg*/, long /*timeout*/) override { return VSCP_ERROR_NOT_SUPPORTED; }
  int setfilter(vscpEventFilter & /*filter*/) override { return VSCP_ERROR_SUCCESS; }
  int getversion(uint8_t *, uint8_t *, uint8_t *, uint8_t *) override { return VSCP_ERROR_SUCCESS; }
  int getinterfaces(std::deque<std::string> & /*iflist*/) override { return VSCP_ERROR_SUCCESS; }
  int getwcyd(uint64_t &wcyd) override
  {
    wcyd = 0;
    return VSCP_ERROR_SUCCESS;
  }
  void setConnectionTimeout(uint32_t /*timeout*/) override {}
  uint32_t getConnectionTimeout(void) override { return 0; }
  void setResponseTimeout(uint32_t /*timeout*/) override {}
  uint32_t getResponseTimeout(void) override { return 0; }
  std::string getConfigAsJson(void) override { return "{}"; }
  bool initFromJson(const std::string & /*config*/) override { return true; }

  int getcount(uint16_t *pcount) override
  {
    *pcount = (uint16_t) m_out.size();
    return VSCP_ERROR_SUCCESS;
  }

  int clear(void) override
  {
    m_out.clear();
    return VSCP_ERROR_SUCCESS;
  }

  int receive(vscpEventEx &ex) override
  {
    if (m_out.empty()) {
      return VSCP_ERROR_RCV_EMPTY;
    }
    ex = m_out.front();
    m_out.pop_front();
    return VSCP_ERROR_SUCCESS;
  }

  int send(vscpEventEx &ex) override
  {
    sent.push_back(ex);
    if (VSCP_CLASS1_PROTOCOL != ex.vscp_class) {
      return VSCP_ERROR_SUCCESS;
    }
    const uint8_t *d = ex.data;

    switch (ex.vscp_type) {

      case VSCP_TYPE_PROTOCOL_EXTENDED_PAGE_READ: {
        if (ex.sizeData < 5 || d[0] != NICKNAME) {
          break;
        }
        uint8_t offset = d[3];
        int count      = d[4] ? d[4] : 256;
        for (int frame = 0; frame * 4 < count; frame++) {
          uint8_t buf[8] = { (uint8_t) frame, d[1], d[2], (uint8_t) (offset + frame * 4) };
          int n          = std::min(4, count - frame * 4);
          for (int i = 0; i < n; i++) {
            buf[4 + i] = regs[(uint8_t) (offset + frame * 4 + i)];
          }
          reply(VSCP_TYPE_PROTOCOL_EXTENDED_PAGE_RESPONSE, buf, (uint8_t) (4 + n));
        }
        break;
      }

      case VSCP_TYPE_PROTOCOL_ENTER_BOOT_LOADER: {
        // [nick, algo, GUID0, GUID3, GUID5, GUID7, pageMSB, pageLSB]
        if (ex.sizeData != 8 || d[0] != NICKNAME || d[1] != VSCP_BOOTLOADER_VSCP || d[2] != NODE_GUID[0] ||
            d[3] != NODE_GUID[3] || d[4] != NODE_GUID[5] || d[5] != NODE_GUID[7] || d[6] != 0 || d[7] != 0) {
          break;
        }
        enterSeen++;
        if (silent || (ignoreEnter > 0 && ignoreEnter--)) {
          break;
        }
        if (nackEnter) {
          reply(VSCP_TYPE_PROTOCOL_NACK_BOOT_LOADER, nullptr, 0);
          break;
        }
        inBoot = true;
        flash.clear();
        m_sum = 0;
        uint8_t buf[8];
        be32(buf, BLOCKSIZE);
        be32(buf + 4, NBLOCKS);
        if (otherNodeAnswers) {
          reply(VSCP_TYPE_PROTOCOL_ACK_BOOT_LOADER, buf, 8, OTHER_NICK);
        }
        reply(VSCP_TYPE_PROTOCOL_ACK_BOOT_LOADER, buf, 8);
        break;
      }

      case VSCP_TYPE_PROTOCOL_START_BLOCK: {
        if (!inBoot || ex.sizeData < 4) {
          break;
        }
        uint32_t block = rd32(d);
        if (block != m_nextBlock || block >= NBLOCKS) {
          reply(VSCP_TYPE_PROTOCOL_START_BLOCK_NACK, nullptr, 0);
          break;
        }
        m_block = block;
        m_buf.clear();
        reply(VSCP_TYPE_PROTOCOL_START_BLOCK_ACK, nullptr, 0);
        break;
      }

      case VSCP_TYPE_PROTOCOL_BLOCK_DATA: {
        if (!inBoot || m_buf.size() + ex.sizeData > BLOCKSIZE) {
          reply(VSCP_TYPE_PROTOCOL_BLOCK_CHUNK_NACK, nullptr, 0);
          break;
        }
        m_buf.insert(m_buf.end(), d, d + ex.sizeData);
        reply(VSCP_TYPE_PROTOCOL_BLOCK_CHUNK_ACK, nullptr, 0);
        if (m_buf.size() == BLOCKSIZE) {
          uint8_t buf[6];
          uint16_t crc = crc_ccitt(m_buf.data(), BLOCKSIZE);
          buf[0]       = (uint8_t) (crc >> 8);
          buf[1]       = (uint8_t) crc;
          be32(buf + 2, m_block);
          reply(VSCP_TYPE_PROTOCOL_BLOCK_DATA_ACK, buf, 6);
        }
        break;
      }

      case VSCP_TYPE_PROTOCOL_PROGRAM_BLOCK_DATA: {
        uint8_t buf[5];
        uint32_t block = ex.sizeData >= 4 ? rd32(d) : 0xFFFFFFFF;
        if (!inBoot || nackProgram || block != m_block || m_buf.size() != BLOCKSIZE) {
          buf[0] = 1;
          be32(buf + 1, block);
          reply(VSCP_TYPE_PROTOCOL_PROGRAM_BLOCK_DATA_NACK, buf, 5);
          break;
        }
        flash.insert(flash.end(), m_buf.begin(), m_buf.end());
        m_sum = (uint16_t) (m_sum + crc_ccitt(m_buf.data(), BLOCKSIZE));
        m_buf.clear();
        m_nextBlock = block + 1;
        be32(buf, block);
        reply(VSCP_TYPE_PROTOCOL_PROGRAM_BLOCK_DATA_ACK, buf, 4);
        break;
      }

      case VSCP_TYPE_PROTOCOL_ACTIVATE_NEW_IMAGE: {
        activateSeen++;
        uint16_t expected = (uint16_t) (m_sum + (corruptActivation ? 1 : 0));
        if (ex.sizeData != 2 || (uint16_t) ((d[0] << 8) | d[1]) != expected || (!inBoot && !activated)) {
          reply(VSCP_TYPE_PROTOCOL_ACTIVATE_NEW_IMAGE_NACK, nullptr, 0);
          break;
        }
        inBoot    = false;
        activated = true; // Committed, a repeated ACTIVATE is acknowledged again
        if (dropActivateAck > 0) {
          dropActivateAck--;
          break;
        }
        reply(VSCP_TYPE_PROTOCOL_ACTIVATE_NEW_IMAGE_ACK, nullptr, 0);
        break;
      }

      default:
        break;
    }
    return VSCP_ERROR_SUCCESS;
  }

  uint16_t sum(void) const { return m_sum; }

  int count(uint16_t type) const
  {
    int n = 0;
    for (auto const &ev : sent) {
      if (VSCP_CLASS1_PROTOCOL == ev.vscp_class && type == ev.vscp_type) {
        n++;
      }
    }
    return n;
  }

private:
  std::deque<vscpEventEx> m_out;
  std::vector<uint8_t> m_buf;
  uint32_t m_block     = 0;
  uint32_t m_nextBlock = 0;
  uint16_t m_sum       = 0;

  static void be32(uint8_t *p, uint32_t v)
  {
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
  }

  static uint32_t rd32(const uint8_t *p)
  {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
  }

  void reply(uint16_t type, const uint8_t *data, uint8_t size, uint8_t nick = NICKNAME)
  {
    vscpEventEx ev;
    memset(&ev, 0, sizeof(ev));
    ev.vscp_class = VSCP_CLASS1_PROTOCOL;
    ev.vscp_type  = type;
    ev.GUID[15]   = nick;
    ev.sizeData   = size;
    if (size) {
      memcpy(ev.data, data, size);
    }
    m_out.push_back(ev);
  }
};

// Write an Intel HEX file with `image` at address 0
std::string
writeHex(const std::vector<uint8_t> &image)
{
  char path[] = "/tmp/vscp-bootdevice-test-XXXXXX";
  int fd      = mkstemp(path);
  EXPECT_GE(fd, 0);
  FILE *f = fdopen(fd, "w");
  for (size_t addr = 0; addr < image.size(); addr += 16) {
    size_t n    = std::min<size_t>(16, image.size() - addr);
    uint8_t sum = (uint8_t) (n + (addr >> 8) + (addr & 0xff));
    fprintf(f, ":%02X%04X00", (unsigned) n, (unsigned) addr);
    for (size_t i = 0; i < n; i++) {
      fprintf(f, "%02X", image[addr + i]);
      sum = (uint8_t) (sum + image[addr + i]);
    }
    fprintf(f, "%02X\n", (uint8_t) (0x100 - sum));
  }
  fprintf(f, ":00000001FF\n");
  fclose(f);
  return path;
}

std::vector<uint8_t>
testImage(size_t size)
{
  std::vector<uint8_t> image(size);
  for (size_t i = 0; i < size; i++) {
    image[i] = (uint8_t) (i * 7 + 3);
  }
  return image;
}

class BootDeviceVscp : public ::testing::Test {
protected:
  FakeBootNode node;
  std::vector<std::string> status;
  std::string hexPath;
  std::vector<uint8_t> image = testImage(600); // 3 blocks, the last padded

  void SetUp() override { hexPath = writeHex(image); }
  void TearDown() override { unlink(hexPath.c_str()); }

  std::function<void(int, const char *)> callback()
  {
    return [this](int, const char *msg) { status.push_back(msg ? msg : ""); };
  }

  void prepare(CBootDevice_VSCP &boot)
  {
    ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.loadIntelHexFile(hexPath));
    boot.setEnterTimeout(200);
    boot.setProgramTimeout(200);
    boot.setActivateTimeout(200);
  }
};

} // namespace

TEST(BootDeviceCrc, CcittTestVector)
{
  crcInit();
  const uint8_t check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
  EXPECT_EQ(0x29B1, crcFast(check, sizeof(check)));
  EXPECT_EQ(0x29B1, crc_ccitt(check, sizeof(check)));
}

TEST_F(BootDeviceVscp, FullUploadActivatesImage)
{
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);

  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  EXPECT_EQ(node.sum(), boot.getActivationCrc());
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceReboot());

  EXPECT_TRUE(node.activated);
  EXPECT_EQ(1, node.count(VSCP_TYPE_PROTOCOL_ENTER_BOOT_LOADER));
  EXPECT_EQ(3, node.count(VSCP_TYPE_PROTOCOL_START_BLOCK));
  EXPECT_EQ(3 * 32, node.count(VSCP_TYPE_PROTOCOL_BLOCK_DATA));
  EXPECT_EQ(3, node.count(VSCP_TYPE_PROTOCOL_PROGRAM_BLOCK_DATA));
  EXPECT_EQ(1, node.count(VSCP_TYPE_PROTOCOL_ACTIVATE_NEW_IMAGE));

  // The programmed image is the file padded with 0xFF to whole blocks
  ASSERT_EQ(3 * BLOCKSIZE, node.flash.size());
  std::vector<uint8_t> padded = image;
  padded.resize(3 * BLOCKSIZE, 0xFF);
  EXPECT_EQ(padded, node.flash);

  // ACTIVATE is the last event and carries the sum of the block CRCs
  const vscpEventEx &last = node.sent.back();
  EXPECT_EQ(VSCP_TYPE_PROTOCOL_ACTIVATE_NEW_IMAGE, last.vscp_type);
  ASSERT_EQ(2, last.sizeData);
  uint16_t sum = 0;
  for (uint32_t b = 0; b < 3; b++) {
    sum = (uint16_t) (sum + crc_ccitt(padded.data() + b * BLOCKSIZE, BLOCKSIZE));
  }
  EXPECT_EQ(sum, (uint16_t) ((last.data[0] << 8) | last.data[1]));
}

TEST_F(BootDeviceVscp, AnswerFromAnotherNodeIsIgnored)
{
  node.otherNodeAnswers = true;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceReboot());
  EXPECT_TRUE(node.activated);
}

TEST_F(BootDeviceVscp, EnterIsSentAgainWhenUnanswered)
{
  node.ignoreEnter = 1; // The application resets into its loader
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  EXPECT_EQ(2, node.enterSeen);
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceReboot());
  EXPECT_TRUE(node.activated);
}

TEST_F(BootDeviceVscp, EnterGivesUpAfterTwoTries)
{
  node.silent = true;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  EXPECT_EQ(VSCP_ERROR_TIMEOUT, boot.deviceInit(ourguid, 0, false));
  EXPECT_EQ(2, node.enterSeen);
}

TEST_F(BootDeviceVscp, EnterNackIsAnError)
{
  node.nackEnter = true;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  EXPECT_EQ(VSCP_ERROR_NACK, boot.deviceInit(ourguid, 0, false));
  EXPECT_EQ(1, node.enterSeen); // A NACK is not retried
}

TEST_F(BootDeviceVscp, ProgramNackFailsTheLoad)
{
  node.nackProgram = true;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  EXPECT_NE(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  EXPECT_TRUE(node.flash.empty());
}

TEST_F(BootDeviceVscp, ActivateNackIsAnError)
{
  node.corruptActivation = true;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  EXPECT_EQ(VSCP_ERROR_NACK, boot.deviceReboot());
  EXPECT_FALSE(node.activated);
  EXPECT_EQ(1, node.activateSeen);
}

TEST_F(BootDeviceVscp, LostActivateAckIsRetried)
{
  node.dropActivateAck = 1;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  EXPECT_EQ(VSCP_ERROR_SUCCESS, boot.deviceReboot());
  EXPECT_EQ(2, node.activateSeen);
  EXPECT_TRUE(node.activated);
}

TEST_F(BootDeviceVscp, NoActivateAnswerTimesOut)
{
  node.dropActivateAck = 5;
  CBootDevice_VSCP boot(&node, NICKNAME, callback());
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad());
  EXPECT_EQ(VSCP_ERROR_TIMEOUT, boot.deviceReboot());
  EXPECT_EQ(2, node.activateSeen);
}

TEST_F(BootDeviceVscp, LoadWithoutStatusCallback)
{
  CBootDevice_VSCP boot(&node, NICKNAME, nullptr);
  prepare(boot);
  cguid ourguid;
  ASSERT_EQ(VSCP_ERROR_SUCCESS, boot.deviceInit(ourguid, 0, false));
  EXPECT_NO_THROW(EXPECT_EQ(VSCP_ERROR_SUCCESS, boot.deviceLoad()));
  EXPECT_EQ(VSCP_ERROR_SUCCESS, boot.deviceReboot());
  EXPECT_TRUE(node.activated);
}
