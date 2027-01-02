#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace rex::ui {
class Presenter;
}

namespace cobalt::ui {

using BugReportDoneFn = std::function<void(bool ok, const std::filesystem::path& out_dir,
                                           const std::string& id, const std::string& detail)>;

// Captures a synchronized lockstep Xenos + Native ForzaTech frame pair
// (xenos.png, native.png, side_by_side.png, native_manifest.json, plus
// native_depth.f32 when `deep` is true). When `target_dir` is empty, saves
// under <user_root>/bug_reports/.
// Runs asynchronously on a worker thread; ignores overlapping requests.
void CaptureBugReportPair(rex::ui::Presenter* presenter, const std::filesystem::path& user_root,
                          const std::filesystem::path& target_dir, bool deep,
                          const std::string& capture_id, BugReportDoneFn on_done = {});

// Waits for any in-flight capture worker to finish before presenter teardown.
void WaitForBugReportCapture();

}  // namespace cobalt::ui
