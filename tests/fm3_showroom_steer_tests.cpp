#include "native_renderer/forzatech_bridge/fm3_car_c4.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>

namespace {

using namespace cobalt::native_renderer::forzatech_bridge::fm3_car_c4;

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void ExpectNear(double a, double b, double eps, const char* msg) {
  if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(a - b) > eps) {
    std::fprintf(stderr, "FAIL: %s (got %.6f, expected %.6f, eps=%.6f)\n", msg, a, b, eps);
    ++g_failures;
  }
}

struct FakeMem {
  std::unordered_map<uint32_t, float> floats;

  void WriteMat4(uint32_t base, const float m[16]) {
    for (int i = 0; i < 16; ++i) {
      floats[base + uint32_t(i * 4)] = m[i];
    }
  }
  void WriteF32(uint32_t addr, float v) { floats[addr] = v; }

  bool ReadF32(uint32_t addr, float& out) const {
    auto it = floats.find(addr);
    if (it == floats.end()) return false;
    out = it->second;
    return true;
  }
};

void MulMat4(const float a[16], const float b[16], float out[16]) {
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      float s = 0.0f;
      for (int k = 0; k < 4; ++k) s += a[r * 4 + k] * b[k * 4 + c];
      out[r * 4 + c] = s;
    }
  }
}

void MakeRotYSub8230E660(float rad, float out[16]) {
  // Exact FM3 sub_8230E660 layout: row0=(cos,0,-sin,0), row2=(sin,0,cos,0).
  const float c = std::cos(rad);
  const float s = std::sin(rad);
  std::memset(out, 0, 16 * sizeof(float));
  out[0] = c;
  out[2] = -s;
  out[5] = 1.0f;
  out[8] = s;
  out[10] = c;
  out[15] = 1.0f;
}

void MakeRotX(float rad, float out[16]) {
  const float c = std::cos(rad);
  const float s = std::sin(rad);
  std::memset(out, 0, 16 * sizeof(float));
  out[0] = 1.0f;
  out[5] = c;
  out[6] = s;
  out[9] = -s;
  out[10] = c;
  out[15] = 1.0f;
}

void MakeRotZ(float rad, float out[16]) {
  const float c = std::cos(rad);
  const float s = std::sin(rad);
  std::memset(out, 0, 16 * sizeof(float));
  out[0] = c;
  out[1] = s;
  out[4] = -s;
  out[5] = c;
  out[10] = 1.0f;
  out[15] = 1.0f;
}

void MakeFlip4368(float out[16]) {
  std::memset(out, 0, 16 * sizeof(float));
  out[0] = 1.0f;
  out[5] = 1.0f;
  out[10] = -1.0f;
  out[15] = 1.0f;
}

void TestPositiveYawSpinCamberAndSign() {
  constexpr uint32_t kPres = 0x50000000u;
  constexpr float kYaw = 0.64577f;          // 37 deg car showroom yaw
  constexpr float kSteerFl = 0.4363323f;    // +25 deg
  constexpr float kSteerFr = 0.4014257f;    // +23 deg
  constexpr float kNegSteer = -0.4363323f;  // -25 deg
  constexpr float kWheelSpin = 1.274f;      // 73 deg spin around axle X
  constexpr float kCamber = -0.035f;        // -2 deg camber around Z
  constexpr float kSteerWheel = 0.52f;

  float m_flip[16], m_ch_in[16], m_ch_912[16];
  MakeFlip4368(m_flip);
  MakeRotYSub8230E660(kYaw, m_ch_in);
  MulMat4(m_flip, m_ch_in, m_ch_912);

  auto write_wheel = [&](FakeMem& mem, int w, float steer) {
    float m_spin[16], m_camber[16], m_steer[16], t1[16], t2[16], m_wh_in[16], m_wh_144[16];
    MakeRotX(kWheelSpin, m_spin);
    MakeRotZ(kCamber, m_camber);
    MakeRotYSub8230E660(steer, m_steer);
    // M_wheel_in = M_spin * M_camber * M_steer * M_chassis_in
    MulMat4(m_spin, m_camber, t1);
    MulMat4(t1, m_steer, t2);
    MulMat4(t2, m_ch_in, m_wh_in);
    MulMat4(m_flip, m_wh_in, m_wh_144);
    mem.WriteMat4(kPres + kCarPresWheelXformBase + uint32_t(w) * kCarPresWheelXformStride, m_wh_144);
  };

  FakeMem mem;
  mem.WriteMat4(kPres + kCarPresChassisXformFlipped, m_ch_912);
  write_wheel(mem, 0, kSteerFl);
  write_wheel(mem, 1, kSteerFr);
  mem.WriteF32(kPres + kCarPresSteerWheelRad, kSteerWheel);

  Fm3ShowroomSteerAngles out{};
  const bool ok = ReadFm3PresentationSteerAngles(
      kPres, [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, out);
  Expect(ok && out.valid, "positive showroom steer read valid");
  Expect(out.has_front_steer[0] && out.has_front_steer[1], "both front wheels decoded");
  Expect(out.has_steer_wheel, "steering wheel angle decoded");
  ExpectNear(out.front_steer_rad[0], kSteerFl, 1e-4, "FL +25 deg matches sub_8230E660");
  ExpectNear(out.front_steer_rad[1], kSteerFr, 1e-4, "FR +23 deg matches sub_8230E660");
  ExpectNear(out.steer_wheel_rad, kSteerWheel, 1e-5, "pres+4640 steer_wheel_rad exact");

  // Negative steer sign preservation.
  write_wheel(mem, 0, kNegSteer);
  write_wheel(mem, 1, kNegSteer);
  mem.WriteF32(kPres + kCarPresSteerWheelRad, -kSteerWheel);
  const bool ok_neg = ReadFm3PresentationSteerAngles(
      kPres, [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, out);
  Expect(ok_neg, "negative showroom steer read valid");
  ExpectNear(out.front_steer_rad[0], kNegSteer, 1e-4, "FL -25 deg sign preserved");
  ExpectNear(out.front_steer_rad[1], kNegSteer, 1e-4, "FR -25 deg sign preserved");
  ExpectNear(out.steer_wheel_rad, -kSteerWheel, 1e-5, "pres+4640 negative sign preserved");
}

void TestNegativeControls() {
  constexpr uint32_t kPres = 0x50000000u;
  Fm3ShowroomSteerAngles out{};

  // NC1: null pres_addr.
  FakeMem mem_empty;
  Expect(!ReadFm3PresentationSteerAngles(
             0u, [&](uint32_t a, float& v) { return mem_empty.ReadF32(a, v); }, out),
         "NC1: null pres_addr rejected");

  // NC2: NaN chassis row.
  FakeMem mem_nan;
  float bad_ch[16]{};
  bad_ch[0] = std::numeric_limits<float>::quiet_NaN();
  bad_ch[10] = -1.0f;
  mem_nan.WriteMat4(kPres + kCarPresChassisXformFlipped, bad_ch);
  Expect(!ReadFm3PresentationSteerAngles(
             kPres, [&](uint32_t a, float& v) { return mem_nan.ReadF32(a, v); }, out),
         "NC2: NaN chassis matrix rejected");
  Expect(!out.valid && out.front_steer_rad[0] == 0.0f && out.steer_wheel_rad == 0.0f,
         "NC2: rejected output zeroed");

  // NC3: uninitialized/zero wheel matrix + valid chassis matrix.
  FakeMem mem_zero_wh;
  float m_flip[16]{};
  MakeFlip4368(m_flip);
  mem_zero_wh.WriteMat4(kPres + kCarPresChassisXformFlipped, m_flip);
  float zero_m[16]{};
  mem_zero_wh.WriteMat4(kPres + kCarPresWheelXformBase, zero_m);
  mem_zero_wh.WriteMat4(kPres + kCarPresWheelXformBase + kCarPresWheelXformStride, zero_m);
  mem_zero_wh.WriteF32(kPres + kCarPresSteerWheelRad, 99.0f);  // bogus out-of-range
  Expect(!ReadFm3PresentationSteerAngles(
             kPres, [&](uint32_t a, float& v) { return mem_zero_wh.ReadF32(a, v); }, out),
         "NC3: zero wheel matrices & out-of-range steer_wheel_rad rejected");
  Expect(!out.has_front_steer[0] && !out.has_front_steer[1] && !out.has_steer_wheel,
         "NC3: all flags false on invalid data");

  // NC4: out-of-range wheel steer (> 1.2 rad = 68.75 deg) rejected while valid FR kept.
  FakeMem mem_oor;
  mem_oor.WriteMat4(kPres + kCarPresChassisXformFlipped, m_flip);
  float m_bad_fl[16]{}, m_good_fr[16]{}, m_tmp[16]{};
  MakeRotYSub8230E660(1.8f, m_tmp);
  MulMat4(m_flip, m_tmp, m_bad_fl);
  MakeRotYSub8230E660(0.35f, m_tmp);
  MulMat4(m_flip, m_tmp, m_good_fr);
  mem_oor.WriteMat4(kPres + kCarPresWheelXformBase, m_bad_fl);
  mem_oor.WriteMat4(kPres + kCarPresWheelXformBase + kCarPresWheelXformStride, m_good_fr);
  Expect(ReadFm3PresentationSteerAngles(
             kPres, [&](uint32_t a, float& v) { return mem_oor.ReadF32(a, v); }, out),
         "NC4: valid FR accepted when FL out-of-range");
  Expect(!out.has_front_steer[0] && out.front_steer_rad[0] == 0.0f,
         "NC4: out-of-range FL rejected");
  Expect(out.has_front_steer[1], "NC4: valid FR retained");
  ExpectNear(out.front_steer_rad[1], 0.35, 1e-4, "NC4: valid FR exact");
}

void TestRaceSteerWheelAuthorityAndNegativeControls() {
  constexpr uint32_t kCar = 0x40000000u;
  constexpr uint32_t kPres = 0x50000000u;
  Fm3RaceSteerWheelSource src = Fm3RaceSteerWheelSource::kZero;

  // Authoritative CCar+14496 (0.0 rad) wins over bogus raw SCarControls.steer (-1.0f).
  {
    FakeMem mem;
    mem.WriteF32(kCar + kCarSteerWheelRad, 0.0f);
    mem.WriteF32(kPres + kCarPresSteerWheelRad, 0.471f);
    const float rad = ReadFm3RaceSteerWheelRad(
        kCar, kPres, -1.0f, [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, &src);
    Expect(src == Fm3RaceSteerWheelSource::kCarField, "race steer uses CCar+14496 first");
    ExpectNear(rad, 0.0, 1e-6, "CCar+14496 0.0 overrides bogus raw steer_in=-1.0");
  }

  // Fallback to pres+4640 when CCar+14496 is unreadable or NaN.
  {
    FakeMem mem;
    mem.WriteF32(kCar + kCarSteerWheelRad, std::numeric_limits<float>::quiet_NaN());
    mem.WriteF32(kPres + kCarPresSteerWheelRad, -0.35f);
    const float rad = ReadFm3RaceSteerWheelRad(
        kCar, kPres, 1.0f, [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, &src);
    Expect(src == Fm3RaceSteerWheelSource::kPresentationField,
           "race steer falls back to pres+4640 when CCar+14496 NaN");
    ExpectNear(rad, -0.35, 1e-6, "pres+4640 exact value preserved");
  }

  // NC5: out-of-range guest fields fall back to clamped control input [-1, 1] * pi/2.
  {
    FakeMem mem;
    mem.WriteF32(kCar + kCarSteerWheelRad, 99.0f);
    mem.WriteF32(kPres + kCarPresSteerWheelRad, std::numeric_limits<float>::infinity());
    const float rad = ReadFm3RaceSteerWheelRad(
        kCar, kPres, -2.5f, [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, &src);
    Expect(src == Fm3RaceSteerWheelSource::kControlFallback,
           "NC5: out-of-range guest fields fall back to control input");
    ExpectNear(rad, -1.5707963, 1e-5, "NC5: control fallback clamped to -pi/2");
  }

  // NC6: all invalid inputs produce 0.0f (kZero).
  {
    FakeMem mem;
    const float rad = ReadFm3RaceSteerWheelRad(
        0u, 0u, std::numeric_limits<float>::quiet_NaN(),
        [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, &src);
    Expect(src == Fm3RaceSteerWheelSource::kZero && rad == 0.0f,
           "NC6: invalid inputs return 0.0f");
  }
}

void TestBridgeWiringGuard() {
  std::ifstream ifs(COBALT_BRIDGE_CPP_PATH);
  Expect(ifs.good(), "bridge source readable");
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const std::string src = ss.str();
  Expect(src.find("ReadFm3PresentationSteerAngles(") != std::string::npos,
         "bridge calls ReadFm3PresentationSteerAngles in showroom branch");
  Expect(src.find("ReadFm3RaceSteerWheelRad(") != std::string::npos,
         "bridge calls ReadFm3RaceSteerWheelRad in race branch");
  Expect(src.find("steer_in * 1.57f") == std::string::npos,
         "bridge retired raw unclamped steer_in * 1.57f");
  Expect(src.find("cs.wheels[0].steer_rad = sr_steer.front_steer_rad[0];") != std::string::npos,
         "bridge populates cs.wheels[0].steer_rad");
  Expect(src.find("cs.wheels[1].steer_rad = sr_steer.front_steer_rad[1];") != std::string::npos,
         "bridge populates cs.wheels[1].steer_rad");
  Expect(src.find("cs.steer_wheel_rad = sr_steer.steer_wheel_rad;") != std::string::npos,
         "bridge populates cs.steer_wheel_rad");
}

}  // namespace

int main() {
  TestPositiveYawSpinCamberAndSign();
  TestNegativeControls();
  TestRaceSteerWheelAuthorityAndNegativeControls();
  TestBridgeWiringGuard();
  if (g_failures != 0) {
    std::fprintf(stderr, "fm3_showroom_steer_tests FAILED (%d failures)\n", g_failures);
    return 1;
  }
  std::printf("fm3_showroom_steer_tests PASS\n");
  return 0;
}
