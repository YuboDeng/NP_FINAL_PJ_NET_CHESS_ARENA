#include "session.hpp"

#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#ifdef NDEBUG
#error "Session tests require assertions; compile without -DNDEBUG"
#endif

using namespace std::chrono_literals;

void test_resume_token() {
    session_manager sm;

    auto pid = sm.guest_login(10, "Alice");
    assert(pid);

    auto original = sm.get_session_by_pid(*pid);
    assert(original);

    std::string token = original->resume_token;
    assert(token.size() == 64);

    // reject resume while online
    assert(!sm.resume(20, token));

    // disconnect
    assert(sm.disconnect(10) == pid);

    // invalid token
    assert(!sm.resume(20, "invalid"));

    // successful resume
    auto recovered = sm.resume(20, token);

    assert(recovered);
    assert(recovered->pid == *pid);
    assert(recovered->cid == 20);
    assert(!recovered->disconnected_at);

    // token rotation
    assert(recovered->resume_token != token);

    // old connection cannot affect new session
    assert(!sm.disconnect(10));

    assert(sm.disconnect(20) == pid);

    // old token is invalid
    assert(!sm.resume(30, token));

    // new token is valid
    assert(sm.resume(30, recovered->resume_token));

    // logout invalidates session
    auto current = sm.get_session_by_cid(30);

    assert(current);
    assert(sm.logout(30) == pid);
    assert(!sm.resume(40, current->resume_token));

    std::cout << "[PASS] Resume Token\n";
}

void test_login() {
    session_manager sm;
    auto r = sm.login(10, 100, "Alice");
    assert(r && r->pid == 0 && !r->old_cid);
    std::cout << "[PASS] Registered Login\n";
}

void test_duplicate_login() {
    session_manager sm;
    auto first = sm.login(10, 100, "Alice");
    auto second = sm.login(20, 100, "Alice");
    assert(first && second);
    assert(first->pid == second->pid && second->old_cid == 10);
    assert(!sm.get_session_by_cid(10));
    auto current = sm.get_session_by_cid(20);
    assert(current && current->pid == second->pid);
    assert(!sm.logout(10) && !sm.disconnect(10));
    assert(sm.logout(20) == second->pid);
    std::cout << "[PASS] Duplicate Login\n";
}

void test_invalid_login() {
    session_manager sm;
    auto alice = sm.login(10, 100, "Alice");
    auto bob = sm.login(20, 200, "Bob");
    assert(alice && bob);
    assert(!sm.login(10, 300, "Charlie"));
    assert(!sm.login(10, 200, "Bob"));
    auto a = sm.login(10, 100, "Alice");
    auto b = sm.login(20, 200, "Bob");
    assert(a && b && a->pid == alice->pid && b->pid == bob->pid);
    assert(!a->old_cid && !b->old_cid);
    std::cout << "[PASS] Invalid Login\n";
}

void test_guest_login() {
    session_manager sm;
    auto a = sm.guest_login(10, "Alice");
    auto b = sm.guest_login(20, "Alice");
    assert(a && b && a != b);
    assert(!sm.guest_login(10, "Bob"));
    assert(!sm.guest_login(30, ""));
    assert(!sm.login(10, 100, "Alice"));
    assert(sm.login(40, 200, "Bob"));
    assert(!sm.guest_login(40, "Charlie"));
    std::cout << "[PASS] Guest Login\n";
}

void test_logout() {
    session_manager sm;
    auto first = sm.login(10, 100, "Alice");
    assert(first && sm.logout(10) == first->pid);
    assert(!sm.logout(10));
    assert(!sm.get_session_by_pid(first->pid));
    auto second = sm.login(10, 100, "Alice");
    assert(second && second->pid != first->pid);
    auto guest = sm.guest_login(20, "Bob");
    assert(guest && sm.logout(20) == guest);
    std::cout << "[PASS] Logout\n";
}

void test_disconnect() {
    session_manager sm;
    auto first = sm.login(10, 100, "Alice");
    assert(first && sm.disconnect(10) == first->pid);
    assert(!sm.disconnect(10));
    assert(!sm.get_session_by_cid(10));
    auto disconnected = sm.get_session_by_pid(first->pid);
    assert(disconnected && !disconnected->cid && disconnected->disconnected_at);
    assert(disconnected->uid == 100);
    assert(sm.get_expired_sessions().empty());
    auto second = sm.login(20, 100, "Alice");
    assert(second && second->pid == first->pid && !second->old_cid);
    auto recovered = sm.get_session_by_pid(first->pid);
    assert(recovered && recovered->cid == 20 && !recovered->disconnected_at);
    assert(!sm.disconnect(10));
    assert(sm.logout(20) == second->pid);
    auto guest = sm.guest_login(30, "Bob");
    assert(guest && sm.disconnect(30) == guest);
    auto offline_guest = sm.get_session_by_pid(*guest);
    assert(offline_guest && !offline_guest->uid && !offline_guest->cid);
    assert(offline_guest->disconnected_at);
    assert(sm.get_expired_sessions().empty());
    std::cout << "[PASS] Disconnect & Recovery\n";
}

void test_lookup() {
    session_manager sm;
    assert(!sm.get_session_by_cid(0) && !sm.get_session_by_pid(0));
    auto a = sm.login(0, 0, "Alice"); // zero is a valid ID
    auto b = sm.guest_login(20, "Guest");
    assert(a && b);
    auto by_cid = sm.get_session_by_cid(0);
    auto by_pid = sm.get_session_by_pid(a->pid);
    assert(by_cid && by_pid);
    assert(by_cid->pid == by_pid->pid && by_pid->uid == 0);
    assert(by_pid->cid == 0 && by_pid->username == "Alice");
    auto g = sm.get_session_by_cid(20);
    assert(g && g->pid == *b && !g->uid && g->username == "Guest");
    assert(!sm.get_session_by_cid(999) && !sm.get_session_by_pid(999));
    std::cout << "[PASS] CID/PID Lookup\n";
}

void test_snapshots() {
    session_manager sm;
    auto a = sm.login(10, 100, "Alice");
    assert(a);
    auto copy = sm.get_session_by_cid(10);
    assert(copy);
    copy->uid = 999;
    copy->cid.reset();
    copy->username = "Changed";
    auto original = sm.get_session_by_pid(a->pid);
    assert(original && original->uid == 100 && original->cid == 10);
    assert(original->username == "Alice");
    assert(sm.remove_session(a->pid));
    assert(copy->username == "Changed" && copy->uid == 999);
    assert(original->username == "Alice");
    std::cout << "[PASS] Snapshot Independence\n";
}

void test_removal() {
    session_manager sm;
    auto a = sm.login(10, 100, "Alice");
    auto b = sm.guest_login(20, "Bob");
    assert(a && b);
    assert(sm.disconnect(10) == a->pid);
    assert(sm.remove_session(a->pid));
    assert(!sm.remove_session(a->pid));
    assert(!sm.get_session_by_pid(a->pid));
    assert(sm.get_session_by_cid(20));
    assert(sm.remove_session(*b)); // general removal interface
    assert(!sm.get_session_by_cid(20));
    auto new_a = sm.login(30, 100, "Alice");
    assert(new_a && new_a->pid != a->pid);
    std::cout << "[PASS] Explicit Removal\n";
}

void test_expiration() {
    session_manager sm;
    // Disconnect in reverse PID order to verify chronological sorting.
    auto later = sm.guest_login(20, "Bob");
    auto earlier = sm.login(10, 100, "Alice");
    auto online = sm.login(30, 200, "Charlie");
    assert(later && earlier && online);
    assert(sm.disconnect(10) == earlier->pid);
    std::this_thread::sleep_for(20ms);
    assert(sm.disconnect(20) == later);
    auto a = sm.get_session_by_pid(earlier->pid);
    auto b = sm.get_session_by_pid(*later);
    assert(a && b && a->disconnected_at && b->disconnected_at);
    assert(*a->disconnected_at < *b->disconnected_at);
    assert(sm.get_expired_sessions().empty());
    std::cout << "Testing session expiration (61 seconds)..." << std::endl;
    std::this_thread::sleep_for(61s);
    // Reconnection must be rejected even before expiration detection.
    assert(!sm.login(40, 100, "Alice"));
    assert(!sm.get_session_by_cid(40));
    auto expired = sm.get_expired_sessions();
    assert(expired.size() == 2);
    assert(expired[0].pid == earlier->pid && expired[1].pid == *later);
    assert(expired[0].uid == 100 && !expired[1].uid);
    assert(!expired[0].cid && !expired[1].cid);
    assert(expired[0].disconnected_at == a->disconnected_at);
    assert(expired[1].disconnected_at == b->disconnected_at);
    // Detection is read-only, and expired identities remain queryable.
    assert(sm.get_expired_sessions().size() == 2);
    auto retained = sm.get_session_by_pid(earlier->pid);
    assert(retained && retained->uid == 100);
    assert(sm.get_session_by_pid(*later));
    auto still_online = sm.get_session_by_cid(30);
    assert(still_online && still_online->pid == online->pid);
    // Application explicitly removes each session after cleanup.
    assert(sm.remove_session(earlier->pid));
    assert(sm.get_expired_sessions().size() == 1);
    assert(sm.remove_session(*later));
    assert(sm.get_expired_sessions().empty());
    assert(!sm.get_session_by_pid(earlier->pid) && !sm.get_session_by_pid(*later));
    auto recovered = sm.login(40, 100, "Alice");
    assert(recovered && recovered->pid != earlier->pid && !recovered->old_cid);
    assert(sm.logout(30) == online->pid);
    assert(!sm.resume(40, a->resume_token));
    assert(!sm.resume(40, b->resume_token));
    std::cout << "[PASS] Deferred Expiration, Order & Reconnection Deadline\n";
}

int main(int argc, char *argv[]) {
    bool slow = argc == 2 && (std::string(argv[1]) == "--expiration" || std::string(argv[1]) == "--slow");
    if (argc > 1 && !slow) {
        std::cerr << "Usage: " << argv[0] << " [--expiration|--slow]\n";
        return 2;
    }
    test_login();
    test_duplicate_login();
    test_invalid_login();
    test_guest_login();
    test_logout();
    test_disconnect();
    test_lookup();
    test_snapshots();
    test_removal();
    test_resume_token();
    if (slow) test_expiration();
    else std::cout << "[SKIP] Expiration (enable with --expiration)\n";
    std::cout << "\nResult: " << (slow ? "11/11" : "10/10") << " test groups passed\n";
}
