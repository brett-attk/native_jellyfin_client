#include "infra/system_volume.hpp"

#include "infra/logging.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#ifdef JF_HAVE_PULSE
#include <pulse/pulseaudio.h>
#endif

namespace jf {

#ifdef JF_HAVE_PULSE

struct SystemVolume::Impl {
  pa_threaded_mainloop* loop = nullptr;
  pa_context* ctx = nullptr;
  ChangeHandler on_change;

  // Guarded by the mainloop lock.
  bool ready = false;
  uint32_t sink_index = PA_INVALID_INDEX;
  std::string sink_name;
  pa_cvolume sink_volume{};

  static void state_cb(pa_context* c, void* ud) {
    auto* self = static_cast<Impl*>(ud);
    switch (pa_context_get_state(c)) {
      case PA_CONTEXT_READY:
        pa_context_set_subscribe_callback(c, &Impl::subscribe_cb, self);
        pa_operation_unref(pa_context_subscribe(
            c,
            static_cast<pa_subscription_mask_t>(PA_SUBSCRIPTION_MASK_SINK |
                                                PA_SUBSCRIPTION_MASK_SERVER),
            nullptr, nullptr));
        self->refresh();
        break;
      case PA_CONTEXT_FAILED:
        self->ready = false;
        JF_LOG_WARN("audio", "system_volume_unavailable", "err",
                    pa_strerror(pa_context_errno(c)));
        break;
      case PA_CONTEXT_TERMINATED:
        self->ready = false;
        break;
      default:
        break;
    }
  }

  static void subscribe_cb(pa_context* c, pa_subscription_event_type_t t,
                           uint32_t idx, void* ud) {
    auto* self = static_cast<Impl*>(ud);
    const auto facility = t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    if (facility == PA_SUBSCRIPTION_EVENT_SERVER) {
      self->refresh();  // default sink may have changed (e.g. headphones)
    } else if (facility == PA_SUBSCRIPTION_EVENT_SINK &&
               idx == self->sink_index) {
      pa_operation_unref(
          pa_context_get_sink_info_by_index(c, idx, &Impl::sink_cb, self));
    }
  }

  static void server_cb(pa_context* c, const pa_server_info* info, void* ud) {
    auto* self = static_cast<Impl*>(ud);
    if (!info || !info->default_sink_name) {
      JF_LOG_WARN("audio", "no_default_sink");
      return;
    }
    pa_operation_unref(pa_context_get_sink_info_by_name(
        c, info->default_sink_name, &Impl::sink_cb, self));
  }

  static void sink_cb(pa_context*, const pa_sink_info* info, int eol,
                      void* ud) {
    auto* self = static_cast<Impl*>(ud);
    if (eol != 0 || !info) {
      return;
    }
    const bool first = !self->ready;
    const bool sink_changed = self->sink_name != (info->name ? info->name : "");
    self->sink_index = info->index;
    self->sink_name = info->name ? info->name : "";
    self->sink_volume = info->volume;
    self->ready = true;
    const int percent = static_cast<int>(std::lround(
        pa_cvolume_max(&info->volume) * 100.0 / PA_VOLUME_NORM));
    if (first || sink_changed) {
      JF_LOG_INFO("audio", "system_sink", "sink", self->sink_name, "volume",
                  percent, "muted", info->mute != 0);
    }
    if (self->on_change) {
      self->on_change(percent, info->mute != 0);
    }
  }

  void refresh() {
    pa_operation_unref(
        pa_context_get_server_info(ctx, &Impl::server_cb, this));
  }
};

SystemVolume::SystemVolume() : impl_(std::make_unique<Impl>()) {}

SystemVolume::~SystemVolume() { stop(); }

void SystemVolume::start(ChangeHandler on_change) {
  if (impl_->loop) {
    return;
  }
  impl_->on_change = std::move(on_change);
  impl_->loop = pa_threaded_mainloop_new();
  if (!impl_->loop) {
    JF_LOG_WARN("audio", "system_volume_unavailable", "err", "mainloop_new");
    return;
  }
  pa_proplist* props = pa_proplist_new();
  pa_proplist_sets(props, PA_PROP_APPLICATION_NAME, "Jellyfin C++ client");
  pa_proplist_sets(props, PA_PROP_APPLICATION_ID, "com.project.jellyfin.cpp");
  impl_->ctx = pa_context_new_with_proplist(
      pa_threaded_mainloop_get_api(impl_->loop), "jellyfin-cpp volume", props);
  pa_proplist_free(props);
  if (!impl_->ctx) {
    JF_LOG_WARN("audio", "system_volume_unavailable", "err", "context_new");
    return;
  }
  pa_context_set_state_callback(impl_->ctx, &Impl::state_cb, impl_.get());
  // NOAUTOSPAWN: never start a sound server just to read the volume.
  if (pa_context_connect(impl_->ctx, nullptr, PA_CONTEXT_NOAUTOSPAWN,
                         nullptr) < 0) {
    JF_LOG_WARN("audio", "system_volume_unavailable", "err",
                pa_strerror(pa_context_errno(impl_->ctx)));
    return;
  }
  if (pa_threaded_mainloop_start(impl_->loop) < 0) {
    JF_LOG_WARN("audio", "system_volume_unavailable", "err", "mainloop_start");
  }
}

void SystemVolume::stop() {
  if (!impl_->loop) {
    return;
  }
  pa_threaded_mainloop_lock(impl_->loop);
  impl_->on_change = nullptr;
  impl_->ready = false;
  if (impl_->ctx) {
    pa_context_set_subscribe_callback(impl_->ctx, nullptr, nullptr);
    pa_context_set_state_callback(impl_->ctx, nullptr, nullptr);
    pa_context_disconnect(impl_->ctx);
    pa_context_unref(impl_->ctx);
    impl_->ctx = nullptr;
  }
  pa_threaded_mainloop_unlock(impl_->loop);
  pa_threaded_mainloop_stop(impl_->loop);
  pa_threaded_mainloop_free(impl_->loop);
  impl_->loop = nullptr;
}

bool SystemVolume::ready() const {
  if (!impl_->loop) {
    return false;
  }
  pa_threaded_mainloop_lock(impl_->loop);
  const bool r = impl_->ready;
  pa_threaded_mainloop_unlock(impl_->loop);
  return r;
}

bool SystemVolume::set_volume(int percent) {
  if (!impl_->loop) {
    return false;
  }
  const pa_volume_t v = static_cast<pa_volume_t>(
      std::clamp(percent, 0, 100) * static_cast<double>(PA_VOLUME_NORM) /
      100.0);
  pa_threaded_mainloop_lock(impl_->loop);
  bool ok = false;
  if (impl_->ready && impl_->ctx && impl_->sink_index != PA_INVALID_INDEX &&
      impl_->sink_volume.channels > 0) {
    // Scale keeps the left/right balance the user set in the desktop mixer.
    pa_cvolume cv = impl_->sink_volume;
    pa_cvolume_scale(&cv, v);
    impl_->sink_volume = cv;
    pa_operation* op = pa_context_set_sink_volume_by_index(
        impl_->ctx, impl_->sink_index, &cv, nullptr, nullptr);
    if (op) {
      pa_operation_unref(op);
      ok = true;
    }
  }
  pa_threaded_mainloop_unlock(impl_->loop);
  return ok;
}

bool SystemVolume::set_muted(bool muted) {
  if (!impl_->loop) {
    return false;
  }
  pa_threaded_mainloop_lock(impl_->loop);
  bool ok = false;
  if (impl_->ready && impl_->ctx && impl_->sink_index != PA_INVALID_INDEX) {
    pa_operation* op = pa_context_set_sink_mute_by_index(
        impl_->ctx, impl_->sink_index, muted ? 1 : 0, nullptr, nullptr);
    if (op) {
      pa_operation_unref(op);
      ok = true;
    }
  }
  pa_threaded_mainloop_unlock(impl_->loop);
  return ok;
}

#else  // !JF_HAVE_PULSE — built without libpulse: mpv volume only.

struct SystemVolume::Impl {};

SystemVolume::SystemVolume() : impl_(std::make_unique<Impl>()) {}
SystemVolume::~SystemVolume() = default;

void SystemVolume::start(ChangeHandler) {
  JF_LOG_INFO("audio", "system_volume_unavailable", "err", "built_without_libpulse");
}
void SystemVolume::stop() {}
bool SystemVolume::ready() const { return false; }
bool SystemVolume::set_volume(int) { return false; }
bool SystemVolume::set_muted(bool) { return false; }

#endif

}  // namespace jf
