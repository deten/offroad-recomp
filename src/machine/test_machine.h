#pragma once
#include <memory>
#include <vector>

#include "core/romset.h"
#include "machine/machine.h"

namespace offroad {

// Phase 1 stand-in for the real Leland machine. It produces frames the same way the
// hardware will (pens + BGR233 palette, 320x240, one per emulated frame) so the clock,
// presentation layer, Original View and input paths can be built and tested now.
//
// It shows:
//  - the romset's background tiles (decoded from bg_gfx, 8x8, 3 bitplanes)
//  - a marker that moves exactly 1 pixel per emulated frame (constant game speed check)
//  - per-player steering dial, gas pedal and nitro lamps
class TestMachine final : public Machine {
public:
    explicit TestMachine(const Romset& roms);
    const char* name() const override { return "Test pattern (phase 1)"; }
    void run_frame(const MachineInputs& in) override;
    const FrameBuffer& frame() const override { return fb_; }
    std::uint64_t frame_number() const override { return frame_; }

    int tile_page() const { return page_; }
    int tile_pages() const;

private:
    void draw();
    void put(int x, int y, std::uint16_t pen);
    void fill(int x, int y, int w, int h, std::uint16_t pen);
    void line(int x0, int y0, int x1, int y1, std::uint16_t pen);
    void circle(int cx, int cy, int r, std::uint16_t pen);

    FrameBuffer fb_;
    std::vector<std::uint8_t> tiles_;  // 4096 tiles * 64 pixels, values 0..7
    std::uint64_t frame_ = 0;
    float dial_[3] = {0, 0, 0};
    MachineInputs last_{};
    int page_ = 0;
};

std::unique_ptr<Machine> make_test_machine(const Romset& roms);

} // namespace offroad
