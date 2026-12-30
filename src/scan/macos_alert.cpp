#include <CoreFoundation/CoreFoundation.h>

#include <array>

#include "scan/os.h"

namespace maior::os {
namespace {

class CfOwner {
 public:
  explicit CfOwner(CFTypeRef ref) : ref_(ref) {}
  CfOwner(const CfOwner&) = delete;
  CfOwner& operator=(const CfOwner&) = delete;
  ~CfOwner() {
    if (ref_ != nullptr) CFRelease(ref_);
  }

  [[nodiscard]] CFTypeRef get() const { return ref_; }

 private:
  CFTypeRef ref_;
};

CFStringRef make_string(const std::string& text) {
  return CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()),
                                 static_cast<CFIndex>(text.size()), kCFStringEncodingUTF8, false);
}

constexpr CFTimeInterval kPollSeconds = 0.25;

}  // namespace

AlertAnswer show_alert(const Alert& alert, std::stop_token stop) {
  const CfOwner title(make_string(alert.title));
  const CfOwner message(make_string(alert.message));
  const CfOwner cancel(make_string(alert.cancel_button));
  const CfOwner confirm(make_string(alert.confirm_button));
  if (!title.get() || !message.get() || !cancel.get() || !confirm.get()) return AlertAnswer::cancel;

  std::array<const void*, 4> keys{
      kCFUserNotificationAlertHeaderKey, kCFUserNotificationAlertMessageKey,
      kCFUserNotificationDefaultButtonTitleKey, kCFUserNotificationAlternateButtonTitleKey};
  std::array<const void*, 4> values{title.get(), message.get(), cancel.get(), confirm.get()};
  const CfOwner fields(CFDictionaryCreate(
      kCFAllocatorDefault, keys.data(), values.data(), static_cast<CFIndex>(keys.size()),
      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
  if (!fields.get()) return AlertAnswer::cancel;

  const auto limit = std::chrono::duration<double>(alert.timeout);
  SInt32 error = 0;
  CFUserNotificationRef note = CFUserNotificationCreate(
      kCFAllocatorDefault, limit.count(), kCFUserNotificationCautionAlertLevel, &error,
      static_cast<CFDictionaryRef>(fields.get()));
  if (note == nullptr) return AlertAnswer::cancel;
  const CfOwner owner(note);
  if (error != 0) return AlertAnswer::cancel;

  const auto deadline = std::chrono::steady_clock::now() + alert.timeout;
  while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
    CFOptionFlags response = 0;
    if (CFUserNotificationReceiveResponse(note, kPollSeconds, &response) == 0) {
      return (response & 0x3) == kCFUserNotificationAlternateResponse ? AlertAnswer::confirm
                                                                      : AlertAnswer::cancel;
    }
  }
  CFUserNotificationCancel(note);
  return AlertAnswer::cancel;
}

}  // namespace maior::os
