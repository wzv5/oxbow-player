#include "pch.h"

#include "Logging.h"
#include "ScreensaverInhibitor.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

namespace {

// 断言名是系统记录标识，不翻译
constexpr IOPMAssertionID kNoAssertion = 0;

} // namespace

struct ScreensaverInhibitorImpl {
    bool inhibited = false;
    IOPMAssertionID assertionId = kNoAssertion;
};

ScreensaverInhibitor::ScreensaverInhibitor(QWidget *hostWindow)
    : QObject(hostWindow), m_impl(std::make_unique<ScreensaverInhibitorImpl>()) {}

ScreensaverInhibitor::~ScreensaverInhibitor() { setInhibited(false); }

void ScreensaverInhibitor::setInhibited(bool inhibited) {
    if (m_impl->inhibited == inhibited)
        return;
    m_impl->inhibited = inhibited;
    if (inhibited) {
        m_impl->assertionId = kNoAssertion;
        const IOReturn result = IOPMAssertionCreateWithName(
            kIOPMAssertionTypePreventUserIdleDisplaySleep, kIOPMAssertionLevelOn,
            CFSTR("oxbow-player: media playback"), &m_impl->assertionId);
        if (result != kIOReturnSuccess) {
            m_impl->assertionId = kNoAssertion;
            OXBOW_LOG_WARNING() << "screensaver: IOPMAssertionCreateWithName failed:" << result;
        }
        return;
    }
    if (m_impl->assertionId != kNoAssertion) {
        const IOReturn result = IOPMAssertionRelease(m_impl->assertionId);
        m_impl->assertionId = kNoAssertion;
        if (result != kIOReturnSuccess)
            OXBOW_LOG_WARNING() << "screensaver: IOPMAssertionRelease failed:" << result;
    }
}
