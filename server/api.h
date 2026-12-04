// SPDX-License-Identifier: GPL-3.0-or-later
// hiraku-server's JSON API (docs/SERVER.md): a second listener beside the game port, started by
// serve, for the server's web pages and an app. Everything under /api/v1/, JSON in and out; who calls
// is a session (log-in: a cookie, and a CSRF value sent back with each change) or a personal token
// (Authorization: Bearer). A thin layer over the accounts (accounts.h): every rule is theirs; the API
// adds who is calling, the shapes, the limits on how often, and what never goes out (a password, PIN,
// hash, a session, token or machine key after the answer that made it, a card's number to anyone but
// its user or an admin). Its own threads and its own connection to the database: the game port's
// calls share the database with it through the database's and the store's locks. hiraku-server's only.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "eamuse/store.h"

namespace hk::srv {

struct ApiOptions {
    bool enabled = true;                 // --no-api: none
    std::string host = "127.0.0.1";      // --api ADDRESS:PORT (local: port 0, any free one, unless said)
    int port = 8081;
    bool api_given = false;              // --api was said
    bool insecure_cookies = false;       // --api-insecure-cookies: the session cookie without Secure (tests on plain HTTP)
    bool trust_proxy = false;            // --api-trust-proxy: the caller is X-Forwarded-For's last hop
    bool quiet = false;
    // The web pages (web/, docs/SERVER.md) served at / on the API's listener: --web DIR, else the
    // first folder with an index.html of: "web" beside the program, ../share/hiraku-server/web
    // beside it, the checkout's web/ when the program is in a build tree (its CMakeCache.txt says
    // where); --no-web: none
    bool web_enabled = true;
    std::string web;
    // The song names' packs (names.h, docs/SERVER.md): --names DIR, else a folder "names" beside the
    // database; no such folder: no names
    std::string names;
    // hiraku-server local (server/main.cpp, docs/SERVER.md "On your own PC"): the pages over a data
    // folder for the one person at this PC. Loopback only, a request whose Host isn't this PC's own
    // name for the port or that comes from another site refused, nothing but /signin served without
    // the session that a one-time address (signin_url) opens; no sign-up, password log-in, tokens,
    // users, arcades or machines; every card of the folder the owner's (Accounts::adopt_cards)
    bool local = false;
    std::function<bool()> game_running;   // local: a game runs on this PC now (the launcher says): no PIN changed then
    // The ee'MALL station's shop folder (local: the data folder's eemall-shop), read by GET
    // /cards/CARD/eemall; "": none (a database's server has no shop)
    std::string eemall_shop;

    // argv[i] taken if it is one of the API's options, i moved past its value: 1 taken, 0 not one of
    // them, 2 wrong (said)
    int option(int argc, char **argv, int &i);
};

class Api {
public:
    // The API over the database `file`, whose things are `store`'s (the serving store: it outlives this)
    Api(const std::string &file, hk::ea::Store &store, const ApiOptions &);
    ~Api();
    Api(const Api &) = delete;
    Api &operator=(const Api &) = delete;
    // Listening, on threads of its own; false: not (error says why)
    bool start(std::string &error);
    void stop();
    // local: a new address that signs a browser in as the PC's owner, once, within five minutes
    // ("" if the system gives no random numbers)
    std::string signin_url();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// hiraku-server health: asks the API at address:port (0.0.0.0: this computer) for /api/v1/health and
// says so in one line; 0 healthy (the server answers and its database does), else 1
int health(const std::string &address, int port);

}  // namespace hk::srv
