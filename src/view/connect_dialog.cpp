#include "view/connect_dialog.hpp"

#include "discovery/lan_discovery.hpp"
#include "infra/logging.hpp"

namespace jf {

ConnectDialog::ConnectDialog(Gtk::Window& parent)
    : Gtk::Dialog("Connect to Jellyfin", parent, true),
      alive_(std::make_shared<bool>(true)) {
  set_default_size(520, 420);
  set_border_width(10);

  auto* content = get_content_area();
  auto* grid = Gtk::manage(new Gtk::Grid());
  grid->set_row_spacing(8);
  grid->set_column_spacing(8);
  content->pack_start(*grid, Gtk::PACK_EXPAND_WIDGET);

  grid->attach(*Gtk::manage(new Gtk::Label("Server URL")), 0, 0, 1, 1);
  url_entry_.set_placeholder_text("http://192.168.1.10:8096");
  url_entry_.set_hexpand(true);
  grid->attach(url_entry_, 1, 0, 1, 1);

  discover_btn_ = Gtk::manage(new Gtk::Button("Discover"));
  discover_btn_->signal_clicked().connect(
      sigc::mem_fun(*this, &ConnectDialog::on_discover));
  grid->attach(*discover_btn_, 2, 0, 1, 1);

  grid->attach(*Gtk::manage(new Gtk::Label("Username")), 0, 1, 1, 1);
  grid->attach(user_entry_, 1, 1, 2, 1);

  grid->attach(*Gtk::manage(new Gtk::Label("Password")), 0, 2, 1, 1);
  pass_entry_.set_visibility(false);
  pass_entry_.set_input_purpose(Gtk::INPUT_PURPOSE_PASSWORD);
  grid->attach(pass_entry_, 1, 2, 2, 1);

  auto* scroll = Gtk::manage(new Gtk::ScrolledWindow());
  scroll->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
  scroll->set_min_content_height(160);
  server_list_.set_selection_mode(Gtk::SELECTION_SINGLE);
  server_list_.signal_row_activated().connect(
      [this](Gtk::ListBoxRow*) { fill_from_selection(); });
  server_list_.signal_row_selected().connect(
      [this](Gtk::ListBoxRow*) { fill_from_selection(); });
  scroll->add(server_list_);
  grid->attach(*scroll, 0, 3, 3, 1);

  status_label_.set_halign(Gtk::ALIGN_START);
  grid->attach(status_label_, 0, 4, 3, 1);

  error_label_.get_style_context()->add_class("error");
  error_label_.set_halign(Gtk::ALIGN_START);
  error_label_.set_line_wrap(true);
  grid->attach(error_label_, 0, 5, 3, 1);

  add_button("Cancel", Gtk::RESPONSE_CANCEL);
  connect_btn_ = add_button("Connect", Gtk::RESPONSE_OK);
  connect_btn_->signal_clicked().connect(
      sigc::mem_fun(*this, &ConnectDialog::on_connect_clicked));

  signal_response().connect([this](int response) {
    if (response == Gtk::RESPONSE_CANCEL || response == Gtk::RESPONSE_DELETE_EVENT) {
      hide();
    }
  });

  show_all_children();
}

void ConnectDialog::set_defaults(const std::string& url,
                                 const std::string& username) {
  url_entry_.set_text(url);
  user_entry_.set_text(username);
}

void ConnectDialog::set_error(const std::string& message) {
  error_label_.set_text(message);
}

void ConnectDialog::set_busy(bool busy) {
  set_sensitive(!busy);
  if (busy) {
    status_label_.set_text("Connecting…");
  }
}

void ConnectDialog::fill_from_selection() {
  auto* row = server_list_.get_selected_row();
  if (!row) {
    return;
  }
  auto* box = dynamic_cast<Gtk::Box*>(row->get_child());
  if (!box) {
    return;
  }
  auto children = box->get_children();
  if (children.size() >= 2) {
    if (auto* name = dynamic_cast<Gtk::Label*>(children[0])) {
      (void)name;
    }
    if (auto* url = dynamic_cast<Gtk::Label*>(children[1])) {
      url_entry_.set_text(url->get_text());
    }
  }
}

void ConnectDialog::on_discover() {
  JF_LOG_INFO("discovery", "lan_scan_begin");
  status_label_.set_text("Searching LAN…");
  error_label_.set_text("");
  discover_btn_->set_sensitive(false);
  for (auto* child : server_list_.get_children()) {
    server_list_.remove(*child);
  }

  auto alive = alive_;
  discovery::LanDiscovery::start(
      [this, alive](const std::string& status) {
        if (!alive || !*alive) {
          return;
        }
        status_label_.set_text(status);
      },
      [this, alive](std::vector<discovery::ServerInfo> servers) {
        if (!alive || !*alive) {
          return;
        }
        discover_btn_->set_sensitive(true);
        JF_LOG_INFO("discovery", "lan_scan_done", "count",
                    static_cast<long long>(servers.size()));
        if (servers.empty()) {
          status_label_.set_text("No servers found. Enter a URL manually.");
          return;
        }
        status_label_.set_text("Select a server (" +
                               std::to_string(servers.size()) + " found)");
        for (const auto& s : servers) {
          auto* row = Gtk::manage(new Gtk::ListBoxRow());
          auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 2));
          box->set_margin_top(4);
          box->set_margin_bottom(4);
          box->set_margin_start(6);
          box->set_margin_end(6);
          auto* name = Gtk::manage(new Gtk::Label(s.name));
          name->set_halign(Gtk::ALIGN_START);
          name->get_style_context()->add_class("title");
          auto* url = Gtk::manage(new Gtk::Label(s.url));
          url->set_halign(Gtk::ALIGN_START);
          box->pack_start(*name, Gtk::PACK_SHRINK);
          box->pack_start(*url, Gtk::PACK_SHRINK);
          row->add(*box);
          server_list_.append(*row);
        }
        server_list_.show_all();
      });
}

void ConnectDialog::on_connect_clicked() {
  ConnectResult result;
  result.server_url = url_entry_.get_text();
  result.username = user_entry_.get_text();
  result.password = pass_entry_.get_text();
  while (!result.server_url.empty() && result.server_url.back() == '/') {
    result.server_url.pop_back();
  }
  if (result.server_url.empty() || result.username.empty()) {
    set_error("Server URL and username are required.");
    JF_LOG_WARN("auth", "connect_validation_failed", "missing",
                result.server_url.empty() ? "server_url" : "username");
    return;
  }
  JF_LOG_INFO("auth", "connect_submitted", "user", result.username, "server",
              result.server_url);
  if (on_connect_) {
    on_connect_(std::move(result));
  }
}

}  // namespace jf
