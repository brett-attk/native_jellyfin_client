/**
 * @file connect_dialog.hpp
 * @brief Server login dialog with optional LAN discovery.
 */
#pragma once

#include <functional>
#include <memory>
#include <string>

#include <gtkmm.h>

namespace jf {

/** Credentials + URL collected when the user clicks Connect. */
struct ConnectResult {
  std::string server_url;
  std::string username;
  std::string password;
};

class ConnectDialog : public Gtk::Dialog {
 public:
  using ConnectCb = std::function<void(ConnectResult)>;

  explicit ConnectDialog(Gtk::Window& parent);

  void set_defaults(const std::string& url, const std::string& username);
  void set_error(const std::string& message);
  void set_busy(bool busy);

  /** Invoked when the user clicks Connect with valid fields. */
  void set_connect_handler(ConnectCb cb) { on_connect_ = std::move(cb); }

 private:
  void on_discover();
  void on_connect_clicked();
  void fill_from_selection();

  Gtk::Entry url_entry_;
  Gtk::Entry user_entry_;
  Gtk::Entry pass_entry_;
  Gtk::ListBox server_list_;
  Gtk::Label status_label_;
  Gtk::Label error_label_;
  Gtk::Button* discover_btn_ = nullptr;
  Gtk::Button* connect_btn_ = nullptr;
  ConnectCb on_connect_;
  /** Shared flag so discovery callbacks no-op after the dialog is destroyed. */
  std::shared_ptr<bool> alive_;
};

}  // namespace jf
