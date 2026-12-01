
#include "../session.hpp"

#include <cassert>
#include <iostream>
#include <algorithm>
#include <chrono>
#include <thread>
#include <string>

void test_login() {
    session_manager sm;

    auto result = sm.login(10, 100, "Alice");

    assert(result.has_value());
    assert(result->pid == 0);
    assert(!result->old_cid.has_value());

    std::cout << "[PASS] Registered Login\n";
}

void test_duplicate_login() {
    session_manager sm;

    auto first = sm.login(10, 100, "Alice");
    auto second = sm.login(20, 100, "Alice");

    assert(first.has_value());
    assert(second.has_value());

    assert(first->pid == second->pid);
    assert(second->old_cid == 10);

    // Old connection is no longer authenticated.
    assert(!sm.logout(10).has_value());
    assert(!sm.disconnect(10).has_value());

    // New connection remains valid.
    assert(sm.logout(20) == second->pid);

    std::cout << "[PASS] Duplicate Login\n";
}

void test_invalid_login() {
    session_manager sm;

    auto alice = sm.login(10, 100, "Alice");
    auto bob = sm.login(20, 200, "Bob");

    assert(alice.has_value());
    assert(bob.has_value());

    // A connection cannot have multiple identities.
    assert(!sm.login(10, 300, "Charlie").has_value());
    assert(!sm.login(10, 200, "Bob").has_value());

    // Existing sessions must remain unchanged.
    auto alice_again = sm.login(10, 100, "Alice");
    auto bob_again = sm.login(20, 200, "Bob");

    assert(alice_again.has_value());
    assert(bob_again.has_value());

    assert(alice_again->pid == alice->pid);
    assert(bob_again->pid == bob->pid);

    assert(!alice_again->old_cid.has_value());
    assert(!bob_again->old_cid.has_value());

    std::cout << "[PASS] Invalid Login\n";
}

void test_guest_login() {
    session_manager sm;

    auto first = sm.guest_login(10, "Alice");
    auto second = sm.guest_login(20, "Alice");

    // Duplicate guest usernames are allowed.
    assert(first.has_value());
    assert(second.has_value());
    assert(first != second);

    // Connection already belongs to a session.
    assert(!sm.guest_login(10, "Bob").has_value());

    // Empty username.
    assert(!sm.guest_login(30, "").has_value());

    // Guest cannot switch identities without logout.
    assert(!sm.login(10, 100, "Alice").has_value());

    // Registered player cannot create another guest.
    assert(sm.login(40, 200, "Bob").has_value());
    assert(!sm.guest_login(40, "Charlie").has_value());

    std::cout << "[PASS] Guest Login\n";
}

void test_logout() {
    session_manager sm;

    auto first = sm.login(10, 100, "Alice");

    assert(first.has_value());

    auto removed = sm.logout(10);

    assert(removed.has_value());
    assert(removed.value() == first->pid);

    // Repeated logout.
    assert(!sm.logout(10).has_value());

    // Login after logout creates a new session.
    auto second = sm.login(10, 100, "Alice");

    assert(second.has_value());
    assert(first->pid != second->pid);

    // Guest logout.
    auto guest = sm.guest_login(20, "Bob");

    assert(guest.has_value());
    assert(sm.logout(20) == guest);

    std::cout << "[PASS] Logout\n";
}

void test_disconnect() {
    session_manager sm;

    auto first = sm.login(10, 100, "Alice");

    assert(first.has_value());

    auto disconnected = sm.disconnect(10);

    assert(disconnected.has_value());
    assert(disconnected.value() == first->pid);

    // Repeated disconnection.
    assert(!sm.disconnect(10).has_value());

    // Session has not expired.
    assert(sm.expire_sessions().empty());

    // Registered player recovers through login.
    auto second = sm.login(20, 100, "Alice");

    assert(second.has_value());
    assert(second->pid == first->pid);
    assert(!second->old_cid.has_value());

    // Old connection cannot affect recovered session.
    assert(!sm.disconnect(10).has_value());
    assert(sm.logout(20) == second->pid);

    // Guest disconnection.
    auto guest = sm.guest_login(30, "Bob");

    assert(guest.has_value());
    assert(sm.disconnect(30) == guest);
    assert(sm.expire_sessions().empty());

    std::cout << "[PASS] Disconnect & Recovery\n";
}

void test_expiration() {
    session_manager sm;

    auto alice = sm.login(10, 100, "Alice");
    auto bob = sm.guest_login(20, "Bob");
    auto charlie = sm.login(30, 200, "Charlie");

    assert(alice.has_value());
    assert(bob.has_value());
    assert(charlie.has_value());

    sm.disconnect(10);
    sm.disconnect(20);

    assert(sm.expire_sessions().empty());

    std::cout << "Testing session expiration (61 seconds)..."
              << std::endl;

    std::this_thread::sleep_for(
        std::chrono::seconds(61)
    );

    // Expired session cannot be recovered before cleanup.
    assert(!sm.login(40, 100, "Alice").has_value());

    auto expired = sm.expire_sessions();

    assert(expired.size() == 2);

    assert(
        std::find(expired.begin(), expired.end(),
                  alice->pid) != expired.end()
    );

    assert(
        std::find(expired.begin(), expired.end(),
                  bob.value()) != expired.end()
    );

    // Expired sessions have already been removed.
    assert(sm.expire_sessions().empty());

    // Online session must remain valid.
    assert(sm.logout(30) == charlie->pid);

    // Login after expiration creates a new session.
    auto result = sm.login(40, 100, "Alice");

    assert(result.has_value());
    assert(result->pid != alice->pid);

    std::cout << "[PASS] Session Expiration\n";
}

int main(int argc, char *argv[]) {
    test_login();
    test_duplicate_login();
    test_invalid_login();
    test_guest_login();
    test_logout();
    test_disconnect();

    if (argc > 1 && std::string(argv[1]) == "--expiration") {
        test_expiration();
    }
    else {
        std::cout << "[SKIP] Session Expiration\n";
    }

    std::cout << "\nAll enabled session tests passed.\n";

    return 0;
}
