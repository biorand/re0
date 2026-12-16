// Co-op enemies and combat (enemy_format.h, combat_format.h, enemy_sync.h): wire formats, batch
// splitting, interpolation, hit routing, and two simulated peers (host and guest), each with its
// own copy of a room's enemies, exchanging messages through two net::Connection objects over a
// simulated lossy, reordering link.

#include "enhanced/coop/combat_format.h"
#include "enhanced/coop/enemy_fall.h"
#include "enhanced/coop/enemy_format.h"
#include "enhanced/coop/enemy_sync.h"
#include "enhanced/coop/enemy_target.h"
#include "enhanced/coop/net_format.h"
#include "enhanced/coop/reliable.h"
#include "enhanced/coop/shot_replay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <vector>

namespace
{
    int g_failures = 0;

    void Check(bool cond, const char* expr, int line)
    {
        if (!cond)
        {
            std::fprintf(stderr, "FAIL (line %d): %s\n", line, expr);
            ++g_failures;
        }
    }
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

using namespace enhanced::coop;
using namespace enhanced::coop::enemy;
using sync::Player;

namespace
{
    EnemyState MakeState(uint16_t room, uint16_t slot, uint8_t type = 0x10)
    {
        EnemyState s;
        s.id = EnemyNetId::Arranged(room, slot);
        s.type = type;
        s.routine = 1;
        s.sub = 1;
        s.pos[0] = 100.0f * slot;
        s.pos[1] = 0;
        s.pos[2] = -50.0f;
        s.yaw = 0.5f;
        s.motion0 = 0x0201;
        s.frame0 = 3;
        s.speed = 1;
        s.hp = 100;
        s.variant = static_cast<uint8_t>(slot % 3);
        s.attr[0] = 0x2000;
        s.meshBits[0] = 0x3C;
        return s;
    }

    template <class T>
    T RoundTrip(const T& m)
    {
        T back{};
        auto bytes = Encode(m);
        CHECK(bytes.size() == EncodedSize(m));
        CHECK(Decode(bytes, back));
        if (!bytes.empty())
        {
            T bad{};
            CHECK(!Decode(bytes.data(), bytes.size() - 1, bad));
        }
        auto longer = bytes;
        longer.push_back(0);
        T bad2{};
        CHECK(!Decode(longer, bad2));
        return back;
    }

    template <class T>
    T CombatRoundTrip(const T& m)
    {
        T back{};
        auto bytes = combat::Encode(m);
        CHECK(bytes.size() == combat::EncodedSize(m));
        CHECK(combat::Decode(bytes, back));
        T bad{};
        CHECK(!combat::Decode(bytes.data(), bytes.size() - 1, bad));
        auto longer = bytes;
        longer.push_back(0);
        CHECK(!combat::Decode(longer, bad));
        return back;
    }
}

// ---- Formats ------------------------------------------------------------------------------------

void TestFormat()
{
    CHECK(kStatesPerPart == 13);
    CHECK(kBatchHeaderSize + kStatesPerPart * kEnemyStateSize <= net::kMaxUnreliableSize);
    CHECK(IsEnemyMessage(0x1C0) && IsEnemyMessage(0x1FF) && !IsEnemyMessage(0x1BF) && !IsEnemyMessage(0x200));
    CHECK(IsBatchMessage(0x1C7) && !IsBatchMessage(0x1C8));

    // EnemyState inside a batch, every field.
    EnemyRoomBatch b;
    b.room = 42;
    b.rosterVersion = 7;
    b.seq = 0xDEADBEEF;
    b.timeMs = 123456;
    b.hitAck = 99;
    EnemyState s = MakeState(42, 17, 0x2A);
    s.id = EnemyNetId::Child(42, 300, 0x45, 3);
    s.flags = kEnemyHidden | kEnemyNoCollision | kEnemyNoCharaPush;
    s.routine = 3;
    s.sub = 9;
    s.motion1 = 0x0305;
    s.frame1 = 7.5f;
    s.speed = 0;
    s.hp = -1;
    s.target = kBilly;
    s.attr[1] = 1;
    s.attr[2] = 2;
    s.attr[3] = 0x80000000u;
    s.state = 0x8 | 0x40000 | 0x80000 | 0x1000000 | 0x2000000 | 0x800000;
    s.meshBits[1] = 0x80000001u;
    s.arg = 0x12345678;
    s.pose = 0x85;
    s.lastAttacker = kRebecca;
    s.lastWeapon = 0x1B;
    s.rot[0] = -32767;
    s.rot[1] = 1;
    s.rot[2] = 0x1234;
    s.rot[3] = -2;
    b.states = {s, MakeState(42, 5)};
    CHECK(EncodedSize(b) == 20 + 2 * 88);
    EnemyRoomBatch back = RoundTrip(b);
    CHECK(back.room == 42 && back.rosterVersion == 7 && back.seq == 0xDEADBEEF && back.timeMs == 123456 && back.hitAck == 99);
    CHECK(back.states.size() == 2);
    EnemyState expect = s;
    expect.state = 0x8 | 0x800000; // the no-copy bits are masked on the wire
    CHECK(back.states[0] == expect);
    CHECK(back.states[0].id.IsChild() && back.states[0].id.childType == 0x45 && back.states[0].id.childIndex == 3);
    CHECK(back.states[0].Dead());
    CHECK(back.states[1] == MakeState(42, 5));

    // Bounds: count past a part, bad part numbers, NaN, bad slot, routine > 4, version.
    {
        auto bytes = Encode(b);
        EnemyRoomBatch bad;
        auto v = bytes;
        v[0] = 1; // an older version
        CHECK(!Decode(v, bad));
        v = bytes;
        v[1] = 1; // part 1 of 1
        CHECK(!Decode(v, bad));
        v = bytes;
        v[2] = 9; // 9 parts
        CHECK(!Decode(v, bad));
        v = bytes;
        v[3] = 3; // count says 3, 2 present
        CHECK(!Decode(v, bad));
        v = bytes;
        v[4] = 0xFF;
        v[5] = 0xFF; // kNoRoom
        CHECK(!Decode(v, bad));
        v = bytes;
        uint32_t nan = 0x7FC00000u;
        std::memcpy(v.data() + 20 + 0x08, &nan, 4); // pos.x of state 0
        CHECK(!Decode(v, bad));
        v = bytes;
        v[20 + 0] = 0xE8;
        v[20 + 1] = 0x04; // slot 0x4E8 (past the table)
        CHECK(!Decode(v, bad));
        v = bytes;
        v[20 + 6] = 5; // routine 5
        CHECK(!Decode(v, bad));
    }

    EnemySpawnInfo info;
    info.room = 9;
    info.version = 3;
    info.entries = {SpawnEntryOf(MakeState(9, 1)), SpawnEntryOf(s)};
    info.entries[1].id.room = 9;
    EnemySpawnInfo info2 = RoundTrip(info);
    CHECK(info2.room == 9 && info2.version == 3 && info2.entries == info.entries);
    CHECK(info2.entries[1].dead && !info2.entries[0].dead);

    EnemyHandoff h;
    h.room = 4;
    h.seq = 5;
    h.timeMs = 6;
    h.hitAck = 7;
    h.states = {MakeState(4, 1), MakeState(4, 2)};
    EnemyHandoff h2 = RoundTrip(h);
    CHECK(h2.room == 4 && h2.seq == 5 && h2.timeMs == 6 && h2.hitAck == 7 && h2.states == h.states);

    EnemyDied d{MakeState(4, 3), 0x12345678};
    CHECK(RoundTrip(d).state == d.state && RoundTrip(d).seq == 0x12345678);
    CHECK(RoundTrip(EnemySpawnRequest{12}).room == 12);

    // Combat.
    combat::ShotFired shot;
    shot.character = kBilly;
    shot.kind = combat::ShotKind::Reload;
    shot.aimDir = 2;
    shot.counter = 65535;
    shot.room = 3;
    shot.weapon = 5;
    shot.aimAngle = -0.25f;
    shot.pos[0] = 1;
    shot.pos[1] = 2;
    shot.pos[2] = 3;
    shot.yaw = 3.1f;
    shot.timeMs = 77;
    auto shot2 = CombatRoundTrip(shot);
    CHECK(shot2.character == kBilly && shot2.kind == combat::ShotKind::Reload && shot2.aimDir == 2 && shot2.counter == 65535 &&
          shot2.room == 3 && shot2.weapon == 5 && shot2.aimAngle == -0.25f && shot2.pos[2] == 3 && shot2.yaw == 3.1f && shot2.timeMs == 77);
    CHECK(combat::Encode(shot).size() == 36);

    combat::EnemyHit hit;
    hit.seq = 9;
    hit.attacker = kRebecca;
    hit.source = combat::HitSource::Projectile;
    hit.target = EnemyNetId::Child(8, 700, 0x41, 2);
    hit.level = 3;
    hit.weapon = 0x1B;
    hit.extra1 = 11;
    hit.extra2 = 12;
    hit.hitPart = 4;
    hit.hitPos[1] = 150;
    hit.attackerPos[0] = -5;
    hit.attackerYaw = 1;
    auto hit2 = CombatRoundTrip(hit);
    CHECK(hit2.seq == 9 && hit2.attacker == kRebecca && hit2.source == combat::HitSource::Projectile && hit2.target == hit.target &&
          hit2.target.room == 8 && hit2.level == 3 && hit2.weapon == 0x1B && hit2.extra1 == 11 && hit2.extra2 == 12 && hit2.hitPart == 4 &&
          hit2.hitPos[1] == 150 && hit2.attackerPos[0] == -5 && hit2.attackerYaw == 1);
    CHECK(combat::Encode(hit).size() == 60);
    {
        combat::EnemyHit zero = hit;
        zero.seq = 0;
        combat::EnemyHit bad;
        CHECK(!combat::Decode(combat::Encode(zero), bad));
    }

    combat::PlayerHit ph;
    ph.seq = 1;
    ph.target = kBilly;
    ph.enemyType = 0x10;
    ph.enemy = EnemyNetId::Arranged(8, 12);
    ph.hitPos[3] = 1;
    ph.group = 2;
    ph.index = 3;
    ph.enemyPos[2] = 4;
    ph.enemyYaw = 5;
    auto ph2 = CombatRoundTrip(ph);
    CHECK(ph2.seq == 1 && ph2.target == kBilly && ph2.enemyType == 0x10 && ph2.enemy == ph.enemy && ph2.enemy.room == 8 &&
          ph2.hitPos[3] == 1 && ph2.group == 2 && ph2.index == 3 && ph2.enemyPos[2] == 4 && ph2.enemyYaw == 5);
    CHECK(combat::Encode(ph).size() == 56);

    combat::GrabEvent g;
    g.seq = 2;
    g.target = kRebecca;
    g.enemyType = 0x40;
    g.enemy = EnemyNetId::Arranged(8, 13);
    g.phase = 3;
    g.damage = -4;
    auto g2 = CombatRoundTrip(g);
    CHECK(g2.seq == 2 && g2.target == kRebecca && g2.enemyType == 0x40 && g2.enemy == g.enemy && g2.phase == 3 && g2.damage == -4);
    CHECK(g2.pull == 0);
    // A Lurker's pull: no phase change, the distance in tenths in the old reserved field.
    g.phase = combat::kGrabNoPhase;
    g.damage = 0;
    g.pull = 70;
    auto g3 = CombatRoundTrip(g);
    CHECK(g3.phase == combat::kGrabNoPhase && g3.damage == 0 && g3.pull == 70);
    CHECK(combat::Encode(g).size() == 20);

    combat::PlayerDied pd;
    pd.character = kRebecca;
    pd.cause = combat::DeathCause::Enemy;
    pd.killer = EnemyNetId::Arranged(8, 13);
    pd.frame = 1000;
    auto pd2 = CombatRoundTrip(pd);
    CHECK(pd2.character == kRebecca && pd2.cause == combat::DeathCause::Enemy && pd2.killer == pd.killer && pd2.frame == 1000);

    combat::GameOver go;
    go.reason = combat::GameOverReason::Retry;
    go.character = kBilly;
    go.frame = 5;
    auto go2 = CombatRoundTrip(go);
    CHECK(go2.reason == combat::GameOverReason::Retry && go2.character == kBilly && go2.frame == 5);

    // HitEffect: the owner's hit-effect call, replayed on the other PC's puppet.
    combat::HitEffect fx;
    fx.enemy = EnemyNetId::Arranged(56, 201);
    fx.type = 0x31;
    fx.fn = combat::HitEffectFn::StingerDamage;
    fx.flags = combat::kHitEffectFromPeer;
    fx.c = 1;
    fx.pos[0] = -12.5f;
    fx.pos[1] = 140;
    fx.a = 6;
    fx.b = -3;
    auto fx2 = CombatRoundTrip(fx);
    CHECK(fx2.enemy == fx.enemy && fx2.enemy.room == 56 && fx2.type == 0x31 && fx2.fn == combat::HitEffectFn::StingerDamage &&
          fx2.flags == combat::kHitEffectFromPeer && fx2.c == 1 && fx2.pos[0] == -12.5f && fx2.pos[1] == 140 && fx2.pos[2] == 0 &&
          fx2.a == 6 && fx2.b == -3);
    CHECK(combat::Encode(fx).size() == 32);
    {
        combat::HitEffect badFn = fx;
        badFn.fn = combat::HitEffectFn::Count;
        combat::HitEffect bad;
        CHECK(!combat::Decode(combat::Encode(badFn), bad));
        combat::HitEffect badRoom = fx;
        badRoom.enemy.room = sync::kRoomCount;
        CHECK(!combat::Decode(combat::Encode(badRoom), bad));
    }
    // An attack effect: the player it hit (a character) and a float argument in b.
    {
        combat::HitEffect at;
        at.enemy = EnemyNetId::Arranged(12, 7);
        at.type = 0x2C;
        at.fn = combat::HitEffectFn::CrawlerAttack;
        at.target = kBilly;
        at.pos[1] = 95.5f;
        at.a = 3;
        float scale = 1.25f;
        std::memcpy(&at.b, &scale, 4);
        auto at2 = CombatRoundTrip(at);
        float scale2 = 0;
        std::memcpy(&scale2, &at2.b, 4);
        CHECK(at2.fn == combat::HitEffectFn::CrawlerAttack && at2.target == kBilly && at2.pos[1] == 95.5f && at2.a == 3 && scale2 == 1.25f);
        combat::HitEffect bad;
        combat::HitEffect noTarget = at;
        noTarget.target = 0; // an attack effect needs the player it hit
        CHECK(!combat::Decode(combat::Encode(noTarget), bad));
        combat::HitEffect badTarget = at;
        badTarget.target = 3;
        CHECK(!combat::Decode(combat::Encode(badTarget), bad));
        combat::HitEffect sound = at;
        sound.fn = combat::HitEffectFn::HunterHitSound; // no target needed
        sound.target = 0;
        CHECK(combat::Decode(combat::Encode(sound), bad) && bad.fn == combat::HitEffectFn::HunterHitSound);
        CHECK(combat::HitEffectPosOnTarget(combat::HitEffectFn::TyrantAttack) && !combat::HitEffectPosOnTarget(combat::HitEffectFn::CenturionDamage) &&
              !combat::HitEffectPosOnTarget(combat::HitEffectFn::DispEffectDamage));
        CHECK(combat::HitEffectNeedsTarget(combat::HitEffectFn::CenturionDamage) && !combat::HitEffectNeedsTarget(combat::HitEffectFn::ZombieBurst) &&
              !combat::HitEffectNeedsTarget(combat::HitEffectFn::LeechCrush));
    }
    // EffectSpawn: a routine's one-shot effect, replayed on the puppet.
    {
        combat::EffectSpawn sp;
        sp.enemy = EnemyNetId::Arranged(40, 12);
        sp.type = 0x31;
        sp.site = 7;
        sp.model = combat::SpawnModel::Player;
        sp.modelChar = kRebecca;
        sp.no = 2;
        sp.joint = 14;
        sp.pos[2] = -3.5f;
        sp.rot[1] = 1.5f;
        sp.color[0] = 0xFFFFFFFF;
        sp.color[1] = 0x10;
        auto sp2 = CombatRoundTrip(sp);
        CHECK(sp2.enemy == sp.enemy && sp2.type == 0x31 && sp2.site == 7 && sp2.model == combat::SpawnModel::Player && sp2.modelChar == kRebecca &&
              sp2.no == 2 && sp2.joint == 14 && sp2.pos[2] == -3.5f && sp2.rot[1] == 1.5f && sp2.color[0] == 0xFFFFFFFF && sp2.color[1] == 0x10 &&
              sp2.common == 0 && sp2.flags == 0);
        CHECK(combat::Encode(sp).size() == 60);
        combat::EffectSpawn none = sp;
        none.model = combat::SpawnModel::None;
        none.modelChar = 0;
        none.joint = -1;
        CHECK(CombatRoundTrip(none).joint == -1);
        combat::EffectSpawn bad;
        combat::EffectSpawn noChar = sp;
        noChar.modelChar = 0; // a player model needs its character
        CHECK(!combat::Decode(combat::Encode(noChar), bad));
        combat::EffectSpawn badSite = sp;
        badSite.site = combat::kSpawnSiteLimit;
        CHECK(!combat::Decode(combat::Encode(badSite), bad));
        combat::EffectSpawn nan = sp;
        nan.rot[0] = std::numeric_limits<float>::quiet_NaN();
        CHECK(!combat::Decode(combat::Encode(nan), bad));
    }
    // The classes whose damage entry draws the generic blood (the shooter draws its own at once).
    CHECK(combat::DrawsGenericBlood(0x10) && combat::DrawsGenericBlood(0x1A) && combat::DrawsGenericBlood(0x50) && combat::DrawsGenericBlood(0x6B));
    CHECK(combat::DrawsGenericBlood(0x2A) && combat::DrawsGenericBlood(0x2F) && combat::DrawsGenericBlood(0x47));
    CHECK(!combat::DrawsGenericBlood(0x2C) && !combat::DrawsGenericBlood(0x31) && !combat::DrawsGenericBlood(0x34) && !combat::DrawsGenericBlood(0x40) &&
          !combat::DrawsGenericBlood(0x43) && !combat::DrawsGenericBlood(0x46) && !combat::DrawsGenericBlood(0x3A));

    // Shot counter: once each, repeats dropped, wrap, a burst capped.
    combat::ShotCounter sc;
    CHECK(sc.Accept(kBilly, 100) == 1);
    CHECK(sc.Accept(kBilly, 100) == 0);
    CHECK(sc.Accept(kBilly, 99) == 0);
    CHECK(sc.Accept(kBilly, 101) == 1);
    CHECK(sc.Accept(kBilly, 103) == 2);
    CHECK(sc.Accept(kBilly, 200) == combat::ShotCounter::kMaxReplay);
    CHECK(sc.Accept(kRebecca, 5) == 1); // independent per character
    combat::ShotCounter wrap;
    CHECK(wrap.Accept(kBilly, 65534) == 1);
    CHECK(wrap.Accept(kBilly, 65535) == 1);
    CHECK(wrap.Accept(kBilly, 0) == 1);
    wrap.Reset();
    CHECK(wrap.Accept(kBilly, 0) == 1); // after a reconnect the first one counts
}

void TestBatchSplit()
{
    for (size_t n : {size_t(0), size_t(1), size_t(13), size_t(14), size_t(15), size_t(28), size_t(29), size_t(40), size_t(112), size_t(130)})
    {
        EnemyRoomBatch whole;
        whole.room = 5;
        whole.seq = 77;
        whole.timeMs = 1000;
        for (size_t i = 0; i < n; i++)
            whole.states.push_back(MakeState(5, static_cast<uint16_t>(i)));
        size_t dropped = 99;
        auto parts = SplitBatch(whole, &dropped);
        size_t kept = std::min(n, kMaxBatchEnemies);
        CHECK(dropped == n - kept);
        size_t expectParts = kept == 0 ? 1 : (kept + 12) / 13;
        CHECK(parts.size() == expectParts);
        std::vector<EnemyState> joined;
        for (size_t p = 0; p < parts.size(); p++)
        {
            CHECK(parts[p].part == p && parts[p].partCount == parts.size() && parts[p].seq == 77 && parts[p].room == 5);
            auto bytes = Encode(parts[p]);
            CHECK(bytes.size() <= net::kMaxUnreliableSize);
            EnemyRoomBatch back;
            CHECK(Decode(bytes, back));
            joined.insert(joined.end(), back.states.begin(), back.states.end());
            CHECK(BatchMessageType(parts[p].part) == 0x1C0 + p);
        }
        CHECK(joined.size() == kept);
        for (size_t i = 0; i < joined.size(); i++)
            CHECK(joined[i] == whole.states[i]);
    }
    // A real connection accepts every part as one unreliable message.
    net::Connection c(1, 0);
    EnemyRoomBatch whole;
    whole.room = 1;
    for (uint16_t i = 0; i < 112; i++)
        whole.states.push_back(MakeState(1, i));
    for (const auto& p : SplitBatch(whole))
    {
        auto bytes = Encode(p);
        CHECK(c.QueueUnreliable(BatchMessageType(p.part), bytes.data(), bytes.size()));
    }
}

// ---- Routing -------------------------------------------------------------------------------------

void TestRouting()
{
    // The table, every combination: self (host/guest) x room owner (self/other) x who.
    for (Player self : {Player::Host, Player::Guest})
    {
        Player other = sync::Other(self);
        // Enemy hit at +0x8C.
        CHECK(RouteEnemyHit(self, self, Actor::LocalPlayer) == HitRoute::ApplyLocal);
        CHECK(RouteEnemyHit(self, self, Actor::Puppet) == HitRoute::Drop);
        CHECK(RouteEnemyHit(self, self, Actor::Other) == HitRoute::ApplyLocal);
        CHECK(RouteEnemyHit(self, other, Actor::LocalPlayer) == HitRoute::SendToOwner);
        CHECK(RouteEnemyHit(self, other, Actor::Puppet) == HitRoute::Drop);
        CHECK(RouteEnemyHit(self, other, Actor::Other) == HitRoute::Drop);
        // The owner applying a received EnemyHit (attacker = its puppet of the shooter).
        CHECK(RouteEnemyHit(self, self, Actor::Puppet, true) == HitRoute::ApplyLocal);
        // Enemy attack on a player at +0x88.
        CHECK(RoutePlayerHit(self, self, Actor::LocalPlayer) == HitRoute::ApplyLocal);
        CHECK(RoutePlayerHit(self, self, Actor::Puppet) == HitRoute::SendToTarget);
        CHECK(RoutePlayerHit(self, other, Actor::LocalPlayer) == HitRoute::Drop);
        CHECK(RoutePlayerHit(self, other, Actor::Puppet) == HitRoute::Drop);
        // The target applying a received PlayerHit (attacker = its puppet of the enemy).
        CHECK(RoutePlayerHit(self, other, Actor::LocalPlayer, true) == HitRoute::ApplyLocal);
        CHECK(RoutePlayerHit(self, other, Actor::Puppet, true) == HitRoute::Drop);
    }

    // Through EnemySync, with the ownership table: (host room, guest room) -> who runs the AI.
    struct Case
    {
        uint16_t hostRoom, guestRoom, enemyRoom;
        Player aiOwner;
    };
    const Case cases[] = {
        {10, 10, 10, Player::Host},  // both in the room: host
        {10, 20, 10, Player::Host},  // host alone
        {10, 20, 20, Player::Guest}, // guest alone
        {10, 20, 30, Player::Host},  // nobody
    };
    for (const auto& c : cases)
    {
        for (Player self : {Player::Host, Player::Guest})
        {
            EnemySyncConfig cfg;
            cfg.self = self;
            EnemySync es(cfg);
            EnemyOutbox out;
            EnemyApply apply;
            es.SetRoom(Player::Host, c.hostRoom, 1000, out, apply);
            es.SetRoom(Player::Guest, c.guestRoom, 1000, out, apply);
            // A host that walks into the guest's room waits for the hand-off: skip that state.
            if (es.Mode() == RoomMode::AwaitingHandoff)
                es.Update(5000, out, apply);
            EnemyNetId id = EnemyNetId::Arranged(c.enemyRoom, 1);
            CHECK(es.AiOwner(c.enemyRoom) == c.aiOwner);
            bool mine = c.aiOwner == self;
            CHECK(es.RouteEnemyHit(id, Actor::LocalPlayer) == (mine ? HitRoute::ApplyLocal : HitRoute::SendToOwner));
            CHECK(es.RouteEnemyHit(id, Actor::Puppet) == HitRoute::Drop);
            CHECK(es.RoutePlayerHit(id, Actor::Puppet) == (mine ? HitRoute::SendToTarget : HitRoute::Drop));
            CHECK(es.RoutePlayerHit(id, Actor::LocalPlayer) == (mine ? HitRoute::ApplyLocal : HitRoute::Drop));
            uint16_t local = self == Player::Host ? c.hostRoom : c.guestRoom;
            if (c.enemyRoom == local)
                CHECK(es.IsPuppet(id) == !mine);
        }
    }
}

void TestTakeoverAction()
{
    EnemyState s = MakeState(1, 1);
    s.routine = 1;
    s.sub = 7;
    s.arg = 3;
    auto a = ChooseTakeoverAction(s);
    CHECK(a.setAction && a.routine == 1 && a.sub == 7 && a.arg == 3);
    s.routine = 3;
    a = ChooseTakeoverAction(s);
    CHECK(a.setAction && a.routine == 3 && a.sub == 7);
    s.routine = 2;
    a = ChooseTakeoverAction(s);
    CHECK(a.setAction && a.routine == 1 && a.sub == 0 && a.arg == 0);
    s.type = kTypeCrow;
    CHECK(!ChooseTakeoverAction(s).setAction);
    // The Queen Leech in a pushed sub (11): its AI starts again at sub 0 (a sub restarted without its saved action
    // ends in the empty sub 16).
    s.type = kTypeQueenLeech;
    s.routine = 1;
    s.sub = 11;
    s.arg = 0;
    a = ChooseTakeoverAction(s);
    CHECK(a.setAction && a.routine == 1 && a.sub == 0 && a.arg == 0);
    s.type = 0x10;
    s.routine = 4;
    CHECK(!ChooseTakeoverAction(s).setAction);
    s.routine = 0;
    CHECK(!ChooseTakeoverAction(s).setAction);
    s.routine = 1;
    s.hp = 0;
    CHECK(!ChooseTakeoverAction(s).setAction);
    s.hp = 10;
    s.state = kStateDead;
    CHECK(!ChooseTakeoverAction(s).setAction);
}

// ---- Interpolation ----------------------------------------------------------------------------

void TestInterpolation()
{
    EnemySyncConfig cfg;
    cfg.self = Player::Guest;
    cfg.interpDelayMs = 100;
    EnemySync es(cfg);
    EnemyOutbox out;
    EnemyApply apply;
    es.SetRoom(Player::Host, 7, 0, out, apply);
    es.SetRoom(Player::Guest, 7, 0, out, apply);
    CHECK(es.Mode() == RoomMode::Puppet);
    EnemyNetId id = EnemyNetId::Arranged(7, 3);
    EnemyState got;
    CHECK(es.Sample(id, 0, got) == PuppetStatus::Unknown);

    auto feed = [&](uint32_t seq, uint32_t ownerTime, uint32_t arrival, float x, float yaw, uint16_t motion, float frame) {
        EnemyRoomBatch b;
        b.room = 7;
        b.seq = seq;
        b.timeMs = ownerTime;
        EnemyState s = MakeState(7, 3);
        s.pos[0] = x;
        s.yaw = yaw;
        s.motion0 = motion;
        s.frame0 = frame;
        b.states = {s};
        auto bytes = Encode(b);
        CHECK(es.OnMessage(BatchMessageType(0), bytes, arrival, apply, out));
    };
    // Owner clock = local clock - 5000 + 20 ms latency.
    const float pi = 3.14159265f;
    feed(1, 10000, 15020, 0, pi - 0.1f, 0x0201, 0);
    feed(2, 10050, 15070, 50, -pi + 0.1f, 0x0201, 3);
    feed(3, 10100, 15120, 100, -pi + 0.3f, 0x0202, 0);
    // Offset = 5020. At local 15145, target owner time 15145 - 5020 - 100 = 10025: halfway 1..2.
    CHECK(es.Sample(id, 15145, got) == PuppetStatus::Drive);
    CHECK(std::fabs(got.pos[0] - 25) < 1e-3f);
    // Yaw the short way round across +-pi: halfway between pi-0.1 and -pi+0.1 is +-pi.
    CHECK(std::fabs(std::fabs(got.yaw) - pi) < 1e-3f);
    CHECK(std::fabs(got.frame0 - 1.5f) < 1e-4f);
    // Between 2 and 3: another motion, so the frame isn't interpolated (holds 2's).
    CHECK(es.Sample(id, 15195, got) == PuppetStatus::Drive);
    CHECK(std::fabs(got.pos[0] - 75) < 1e-3f);
    CHECK(got.frame0 == 3 && got.motion0 == 0x0201);
    // Past the newest: hold the newest. Before the oldest: hold the oldest.
    CHECK(es.Sample(id, 20000, got) == PuppetStatus::Drive && got.pos[0] == 100);
    CHECK(es.Sample(id, 15000, got) == PuppetStatus::Drive && got.pos[0] == 0);
    // A late or repeated sample is stale and changes nothing.
    feed(2, 10050, 15200, 999, 0, 0x0201, 0);
    feed(3, 10100, 15200, 999, 0, 0x0201, 0);
    CHECK(es.Stats().statesStale == 2);
    CHECK(es.Sample(id, 20000, got) == PuppetStatus::Drive && got.pos[0] == 100);
    // Jitter only adds delay: a later arrival doesn't move the offset back.
    feed(4, 10150, 15400, 150, 0, 0x0202, 1);
    CHECK(es.Sample(id, 15245, got) == PuppetStatus::Drive && got.pos[0] > 115 && got.pos[0] < 130);
    // Another room's batch is ignored.
    EnemyRoomBatch other;
    other.room = 8;
    other.seq = 9;
    other.states = {MakeState(8, 4)};
    CHECK(es.OnMessage(BatchMessageType(0), Encode(other), 15500, apply, out));
    CHECK(es.Stats().statesIgnored == 1);
    // A part sent under another part's id is malformed.
    CHECK(!es.OnMessage(BatchMessageType(1), Encode(other), 15500, apply, out));
    // Death in a batch: Dying, reported once.
    EnemyRoomBatch dead;
    dead.room = 7;
    dead.seq = 10;
    dead.timeMs = 10200;
    EnemyState ds = MakeState(7, 3);
    ds.hp = 0;
    ds.routine = 2;
    dead.states = {ds};
    apply.Clear();
    es.OnMessage(BatchMessageType(0), Encode(dead), 15600, apply, out);
    es.OnMessage(static_cast<uint16_t>(EnemyMessage::Died), Encode(EnemyDied{ds}), 15610, apply, out);
    CHECK(apply.deaths.size() == 1);
    CHECK(es.Sample(id, 15700, got) == PuppetStatus::Dying && got.hp == 0 && got.routine == 2);
    // The owner's enemy gets back up (seen in game: a zombie at -2 HP stood up with 10): the next
    // live state ends Dying, and the puppet is driven again.
    EnemyRoomBatch alive = dead;
    alive.seq = 11;
    alive.timeMs = 10300;
    alive.states[0].hp = 10;
    alive.states[0].routine = 1;
    es.OnMessage(BatchMessageType(0), Encode(alive), 15700, apply, out);
    CHECK(es.Stats().revived == 1);
    CHECK(es.Sample(id, 20000, got) == PuppetStatus::Drive && got.hp == 10 && got.routine == 1);
}

// ---- Two peers over a lossy link -------------------------------------------------------------

namespace
{
    // One PC's "game": the enemy units of its current room, and its player.
    struct Peer
    {
        struct Unit
        {
            EnemyState s;
            float vel[3] = {};
            int hitsTaken = 0;
        };

        EnemySync es;
        uint16_t room = kNoRoom;
        std::map<uint32_t, Unit> units;
        int16_t playerHp = 100;
        int playerHitsTaken = 0;
        int shotsReplayed = 0;
        int deathsSeen = 0;
        int takeovers = 0;
        int takeoversFromHandoff = 0;
        int becamePuppet = 0;
        int rosterChanges = 0;
        std::vector<Takeover> lastTakeovers;
        EnemyOutbox out;

        static EnemySyncConfig Config(Player p)
        {
            EnemySyncConfig c;
            c.self = p;
            c.localCharacter = p == Player::Host ? kRebecca : kBilly;
            return c;
        }

        explicit Peer(Player p) : es(Config(p))
        {
            es.SetCollector([this](uint16_t r, std::vector<EnemyState>& states) {
                if (r != room)
                    return;
                for (auto& [k, u] : units)
                    states.push_back(u.s);
            });
        }

        // Builds the room's units the way loadCharRaw would: same slots and types on both PCs, but
        // HP, variant and pose rolled locally (`roll` differs per PC).
        void SpawnRoom(uint16_t r, int count, int roll)
        {
            units.clear();
            for (int i = 0; i < count; i++)
            {
                Unit u;
                u.s = MakeState(r, static_cast<uint16_t>(200 + i));
                u.s.hp = static_cast<int16_t>(60 + (roll * 7 + i) % 40);
                u.s.variant = static_cast<uint8_t>((roll + i) % 3);
                u.vel[0] = 0.1f * static_cast<float>(i + 1); // units per ms
                u.vel[2] = -0.05f * static_cast<float>(i);
                units[u.s.id.Key()] = u;
            }
        }

        void Apply(EnemyApply& a)
        {
            for (auto& t : a.takeovers)
            {
                takeovers++;
                if (t.fromHandoff)
                    takeoversFromHandoff++;
                for (const auto& s : t.states)
                {
                    Unit& u = units[s.id.Key()];
                    u.s = s;
                    (void)ChooseTakeoverAction(s);
                }
                for (const auto& h : t.unackedHits)
                    ApplyEnemyHit(h);
                lastTakeovers.push_back(t);
            }
            becamePuppet += static_cast<int>(a.becamePuppets.size());
            for (const auto& h : a.enemyHits)
                ApplyEnemyHit(h);
            for (const auto& h : a.playerHits)
            {
                playerHp = static_cast<int16_t>(playerHp - 5);
                playerHitsTaken++;
                (void)h;
            }
            for (const auto& g : a.grabs)
                playerHp = static_cast<int16_t>(playerHp - g.damage);
            deathsSeen += static_cast<int>(a.deaths.size());
            for (const auto& sh : a.shots)
                shotsReplayed += sh.count;
            rosterChanges += static_cast<int>(a.rosterChanged.size());
            a.Clear();
        }

        void ApplyEnemyHit(const combat::EnemyHit& h)
        {
            auto it = units.find(h.target.Key());
            if (it == units.end())
                return;
            CHECK(es.RouteEnemyHit(h.target, Actor::Puppet, true) == HitRoute::ApplyLocal);
            Unit& u = it->second;
            u.hitsTaken++;
            u.s.hp = static_cast<int16_t>(u.s.hp - 10);
            if (u.s.hp <= 0)
                u.s.state |= kStateDead;
        }

        // The local player shoots enemy `key`: what the +0x8C hook does.
        void Shoot(uint32_t key)
        {
            Unit& u = units[key];
            switch (es.RouteEnemyHit(u.s.id, Actor::LocalPlayer))
            {
            case HitRoute::ApplyLocal:
            {
                combat::EnemyHit h;
                h.target = u.s.id;
                ApplyEnemyHit(h);
                break;
            }
            case HitRoute::SendToOwner:
            {
                combat::EnemyHit h;
                h.target = u.s.id;
                h.level = 1;
                h.weapon = 3;
                es.SendEnemyHit(h, out);
                break;
            }
            default:
                CHECK(false);
            }
        }

        void Frame(uint32_t now, uint32_t dt)
        {
            for (auto& [k, u] : units)
            {
                if (!es.IsPuppet(u.s.id))
                {
                    if (u.s.Dead())
                        continue;
                    for (int i = 0; i < 3; i++)
                        u.s.pos[i] += u.vel[i] * static_cast<float>(dt); // "AI"
                    continue;
                }
                EnemyState t;
                if (es.Sample(u.s.id, now, t) == PuppetStatus::Drive)
                {
                    uint8_t type = u.s.type; // the glue writes the state, not the unit's class
                    u.s = t;
                    u.s.type = type;
                }
            }
            EnemyApply a;
            es.Update(now, out, a);
            Apply(a);
        }

        void SetRoom(Player p, uint16_t r, uint32_t now)
        {
            EnemyApply a;
            es.SetRoom(p, r, now, out, a);
            Apply(a);
        }
    };

    struct World
    {
        struct InFlight
        {
            uint64_t at;
            int to;
            std::vector<uint8_t> data;
        };

        Peer host{Player::Host};
        Peer guest{Player::Guest};
        net::Connection a;
        net::Connection b;
        std::mt19937 rng;
        double loss = 0;
        uint32_t latencyMs = 10;
        uint32_t jitterMs = 0;
        uint64_t now = 1000;
        std::vector<InFlight> wire;

        explicit World(uint32_t seed) : a(0x55, 1000), b(0x55, 1000), rng(seed) {}

        Peer& P(int i) { return i == 0 ? host : guest; }
        net::Connection& C(int i) { return i == 0 ? a : b; }
        uint32_t Now() const { return static_cast<uint32_t>(now); }
        double Uniform() { return std::uniform_real_distribution<double>(0, 1)(rng); }

        void Flush(int i)
        {
            for (auto& m : P(i).out.reliable)
                CHECK(C(i).QueueReliable(m.type, m.payload.data(), m.payload.size()));
            for (auto& m : P(i).out.unreliable)
                CHECK(C(i).QueueUnreliable(m.type, m.payload.data(), m.payload.size()));
            P(i).out.Clear();
        }

        // Both players change room "at once": each PC learns its own change now and the other's
        // through the network (here: after `delayMs`).
        void Move(Player p, uint16_t r, uint32_t delayMs = 30)
        {
            Peer& self = p == Player::Host ? host : guest;
            Peer& other = p == Player::Host ? guest : host;
            self.SetRoom(p, r, Now());
            self.room = r;
            Flush(p == Player::Host ? 0 : 1);
            Run(delayMs);
            other.SetRoom(p, r, Now());
            Flush(p == Player::Host ? 1 : 0);
        }

        void Step(uint32_t ms = 16)
        {
            now += ms;
            for (int i = 0; i < 2; i++)
            {
                P(i).Frame(Now(), ms);
                Flush(i);
            }
            std::vector<InFlight> due, later;
            for (auto& f : wire)
                (f.at <= now ? due : later).push_back(std::move(f));
            wire = std::move(later);
            std::stable_sort(due.begin(), due.end(), [](const InFlight& x, const InFlight& y) { return x.at < y.at; });
            for (auto& f : due)
                C(f.to).OnPacket(f.data.data(), f.data.size(), now);
            for (int i = 0; i < 2; i++)
            {
                net::Message m;
                while (C(i).Receive(m))
                {
                    EnemyApply apply;
                    CHECK(P(i).es.OnMessage(m.type, m.payload, Now(), apply, P(i).out));
                    P(i).Apply(apply);
                }
                Flush(i);
                std::vector<std::vector<uint8_t>> packets;
                C(i).Update(now, packets);
                for (auto& p : packets)
                {
                    if (Uniform() < loss)
                        continue;
                    uint64_t at = now + latencyMs + (jitterMs ? rng() % (jitterMs + 1) : 0);
                    wire.push_back(InFlight{at, 1 - i, std::move(p)});
                }
            }
        }

        void Run(uint32_t ms)
        {
            for (uint32_t t = 0; t < ms; t += 16)
                Step();
        }
    };

    // How far the guest's puppets are from the host's units, as the owner time their positions
    // stand for (the units move in straight lines): every puppet must be on its unit's line, at a
    // time within [lo, hi] ms behind now.
    bool PuppetsFollow(World& w, float& worstLagMs, float& bestLagMs)
    {
        worstLagMs = 0;
        bestLagMs = std::numeric_limits<float>::max();
        for (auto& [k, hu] : w.host.units)
        {
            auto it = w.guest.units.find(k);
            if (it == w.guest.units.end())
                return false;
            const EnemyState& g = it->second.s;
            const EnemyState& h = hu.s;
            float vx = hu.vel[0];
            float lagMs = (h.pos[0] - g.pos[0]) / vx; // the host's unit is `lag` ms ahead
            float expectZ = h.pos[2] - hu.vel[2] * lagMs;
            if (std::fabs(expectZ - g.pos[2]) > 0.05f + std::fabs(hu.vel[2]) * 1.0f)
                return false;
            worstLagMs = std::max(worstLagMs, lagMs);
            bestLagMs = std::min(bestLagMs, lagMs);
        }
        return true;
    }
}

void TestSharedRoom(double loss, uint32_t jitter, uint32_t seed, const char* name)
{
    World w(seed);
    w.loss = loss;
    w.jitterMs = jitter;
    w.host.SpawnRoom(10, 30, 1); // 30 enemies: 3 parts
    w.guest.SpawnRoom(10, 30, 2);
    w.Move(Player::Host, 10);
    w.Move(Player::Guest, 10);
    CHECK(w.host.es.Mode() == RoomMode::Owner);
    CHECK(w.guest.es.Mode() == RoomMode::Puppet);
    w.Run(1500);

    // The guest got the roster and matches it.
    CHECK(w.guest.rosterChanges >= 1);
    std::vector<LocalEnemy> local;
    for (auto& [k, u] : w.guest.units)
        local.push_back(LocalEnemy{u.s.id, u.s.type});
    CHECK(w.guest.es.CompareRoster(local).Ok());
    // HP and variant come from the owner, not the guest's own rolls.
    for (auto& [k, u] : w.host.units)
    {
        CHECK(w.guest.units[k].s.hp == u.s.hp);
        CHECK(w.guest.units[k].s.variant == u.s.variant);
    }
    float worst = 0, best = 0;
    CHECK(PuppetsFollow(w, worst, best));
    // 100 ms playback delay + latency (+ jitter, + one 50 ms interval when samples were lost).
    CHECK(best >= 100 + 10 - 17);
    CHECK(worst <= 100 + 10 + static_cast<float>(jitter) + (loss > 0 ? 120 : 20));
    CHECK(w.host.es.Stats().partsSent >= 3 * w.host.es.Stats().batchesSent - 3);
    CHECK(w.host.es.Stats().batchesSent >= 25 && w.host.es.Stats().batchesSent <= 34); // ~20 Hz
    if (g_failures)
        std::fprintf(stderr, "  (%s: lag %.1f..%.1f ms)\n", name, best, worst);

    // Guest shoots: hits go to the host, are applied exactly once, and come back as HP.
    uint32_t k0 = EnemyNetId::Arranged(10, 200).Key();
    uint32_t k1 = EnemyNetId::Arranged(10, 201).Key();
    int16_t hp0 = w.host.units[k0].s.hp;
    for (int i = 0; i < 3; i++)
    {
        w.guest.Shoot(k0);
        w.Step();
    }
    w.guest.Shoot(k1);
    w.Run(1500);
    CHECK(w.host.units[k0].hitsTaken == 3);
    CHECK(w.host.units[k1].hitsTaken == 1);
    CHECK(w.guest.units[k0].hitsTaken == 0); // dropped locally
    CHECK(w.host.units[k0].s.hp == hp0 - 30);
    CHECK(w.guest.units[k0].s.hp == hp0 - 30);
    CHECK(w.guest.es.UnackedHits() == 0);
    CHECK(w.host.es.Stats().hitsApplied == 4 && w.host.es.Stats().hitsDuplicate == 0);

    // Host shoots: applied at once, locally.
    w.host.Shoot(k1);
    CHECK(w.host.units[k1].hitsTaken == 2);

    // An enemy attacks the guest's puppet on the host: forwarded, applied once on the guest.
    EnemyNetId attacker = w.host.units[k0].s.id;
    CHECK(w.host.es.RoutePlayerHit(attacker, Actor::Puppet) == HitRoute::SendToTarget);
    combat::PlayerHit ph;
    ph.target = kBilly;
    ph.enemy = attacker;
    w.host.es.SendPlayerHit(ph, w.host.out);
    combat::GrabEvent g;
    g.target = kBilly;
    g.enemy = attacker;
    g.phase = 3;
    g.damage = 7;
    w.host.es.SendGrab(g, w.host.out);
    w.Run(1000);
    CHECK(w.guest.playerHitsTaken == 1);
    CHECK(w.guest.playerHp == 100 - 5 - 7);
    CHECK(w.host.playerHp == 100);

    // Shots: cosmetic replay, once each.
    combat::ShotFired s;
    s.room = 10;
    for (int i = 0; i < 5; i++)
        w.guest.es.SendShot(s, w.guest.out);
    w.Run(1000);
    CHECK(w.host.shotsReplayed == 5);

    // Kill an enemy on the host: the guest gets the death once, then the puppet is Dying.
    for (int i = 0; i < 20 && !w.host.units[k1].s.Dead(); i++)
        w.host.Shoot(k1);
    CHECK(w.host.units[k1].s.Dead());
    w.Run(1000);
    CHECK(w.guest.deathsSeen == 1);
    EnemyState t;
    CHECK(w.guest.es.Sample(w.guest.units[k1].s.id, w.Now(), t) == PuppetStatus::Dying);
    CHECK(w.host.es.Stats().deathsSent == 1);

    // It gets back up on the host: the guest's puppet follows it again, and a second death is
    // reported again.
    w.host.units[k1].s.hp = 10;
    w.host.units[k1].s.state &= ~kStateDead;
    w.Run(1000);
    CHECK(w.guest.es.Sample(w.guest.units[k1].s.id, w.Now(), t) == PuppetStatus::Drive && t.hp == 10);
    w.host.units[k1].s.hp = 0;
    w.Run(1000);
    CHECK(w.host.es.Stats().deathsSent == 2);
    CHECK(w.guest.es.Sample(w.guest.units[k1].s.id, w.Now(), t) == PuppetStatus::Dying);
}

// Open items day (16 Dec 2026): an EnemySync made anew on one PC while the other's goes on, on the same connection (the
// guest's Quit to title and rejoin). Its EnemyRestart, the first thing it sends, makes the other PC forget the old one's
// seqs. Before, the host dropped the new guest's first hits on its enemies, its enemies' hits on the host and its
// shots as duplicates (and a guest the new host's states as stale). who: 0 the guest restarts, 1 the host, 2 both at
// once, 3 the guest twice in a row (two markers arrive).
void TestEnemyRestart(int who)
{
    World w(80 + static_cast<uint32_t>(who));
    w.host.SpawnRoom(10, 2, 1);
    w.guest.SpawnRoom(10, 2, 2);
    w.Move(Player::Host, 10);
    w.Move(Player::Guest, 10);
    w.Run(1000);
    CHECK(w.host.es.Mode() == RoomMode::Owner && w.guest.es.Mode() == RoomMode::Puppet);
    uint32_t k0 = EnemyNetId::Arranged(10, 200).Key();
    EnemyNetId attacker = w.host.units[k0].s.id;
    // Each kind once both ways: the guest's hit on a host enemy and its shot, the host enemy's hit on the guest, and a
    // hit of an enemy the guest runs on the host (posted directly: no room of the guest's here).
    auto exchange = [&]() {
        int hits = w.host.units[k0].hitsTaken, shots = w.host.shotsReplayed;
        int guestTaken = w.guest.playerHitsTaken, hostTaken = w.host.playerHitsTaken;
        w.guest.Shoot(k0);
        combat::ShotFired sf;
        sf.room = 10;
        w.guest.es.SendShot(sf, w.guest.out);
        combat::PlayerHit ph;
        ph.target = kBilly;
        ph.enemy = attacker;
        w.host.es.SendPlayerHit(ph, w.host.out);
        ph.target = kRebecca;
        ph.enemy = EnemyNetId::Arranged(20, 200);
        w.guest.es.SendPlayerHit(ph, w.guest.out);
        w.Run(1500);
        bool ok = w.host.units[k0].hitsTaken == hits + 1 && w.host.shotsReplayed == shots + 1 &&
                  w.guest.playerHitsTaken == guestTaken + 1 && w.host.playerHitsTaken == hostTaken + 1;
        CHECK(w.host.units[k0].hitsTaken == hits + 1);
        CHECK(w.host.shotsReplayed == shots + 1);
        CHECK(w.guest.playerHitsTaken == guestTaken + 1);
        CHECK(w.host.playerHitsTaken == hostTaken + 1);
        return ok;
    };
    for (int i = 0; i < 3; i++)
        exchange();

    // A new EnemySync on that PC, in the same room as before (the glue's first playable frame: both rooms).
    auto restart = [&](Peer& p) {
        p.es = EnemySync(Peer::Config(p.es.Self()));
        p.es.SetCollector([&p](uint16_t r, std::vector<EnemyState>& states) {
            if (r != p.room)
                return;
            for (auto& [k, u] : p.units)
                states.push_back(u.s);
        });
        p.out.Clear();
        p.es.Begin(p.out);
        CHECK(p.out.reliable.size() == 1 && p.out.reliable[0].type == static_cast<uint16_t>(EnemyMessage::Restart));
        p.SetRoom(Player::Host, 10, w.Now());
        p.SetRoom(Player::Guest, 10, w.Now());
    };
    if (who == 0 || who == 2 || who == 3)
        restart(w.guest);
    if (who == 1 || who == 2)
        restart(w.host);
    if (who == 3)
    {
        w.Flush(1);
        restart(w.guest);
    }
    w.Run(1500); // a new host waits out the hand-off it expects, then runs the room
    CHECK(w.host.es.Mode() == RoomMode::Owner && w.guest.es.Mode() == RoomMode::Puppet);
    CHECK(w.host.es.Stats().restartsReceived + w.guest.es.Stats().restartsReceived >= (who >= 2 ? 2u : 1u));
    uint32_t stale = w.guest.es.Stats().statesStale;
    bool ok = true;
    for (int i = 0; i < 3; i++)
        ok = exchange() && ok;
    CHECK(w.guest.es.Stats().statesStale == stale); // a new host's states aren't older than the old one's
    float worst = 0, best = 0;
    CHECK(PuppetsFollow(w, worst, best));
    std::printf("enemy restart %d: %s (restarts received: host %u, guest %u; duplicates: hits %u, player hits %u)\n", who,
                ok ? "every stream goes on" : "FAILED", w.host.es.Stats().restartsReceived, w.guest.es.Stats().restartsReceived,
                w.host.es.Stats().hitsDuplicate, w.host.es.Stats().playerHitsDuplicate + w.guest.es.Stats().playerHitsDuplicate);

    EnemyRestart r;
    auto bytes = Encode(r);
    CHECK(bytes.size() == 4 && Decode(bytes, r));
}

// M14: which non-playable frames still exchange states and deaths (tr06 T10 fires with the last
// kill and waits for it on both PCs).
void TestEventFrames()
{
    CHECK(ExchangeOnEventFrame(13, 6, 6));
    CHECK(ExchangeOnEventFrame(12, 6, 6));
    CHECK(!ExchangeOnEventFrame(1, 6, 6));  // playable: EnemyOnPlayable does it
    CHECK(!ExchangeOnEventFrame(14, 6, 6)); // game over
    CHECK(!ExchangeOnEventFrame(4, 6, 6));  // a menu
    CHECK(!ExchangeOnEventFrame(13, 7, 6)); // the player is in the next room already (a door)
    CHECK(!ExchangeOnEventFrame(13, kNoRoom, 6));
    CHECK(!ExchangeOnEventFrame(13, kNoRoom, kNoRoom)); // left the room (EnemyOnLocalLeave)

    // The owner's last kill starts the event: only Update runs there (no glue apply), and the death
    // still goes out, and the puppet's PC sees it Dying without applying anything.
    World w(1);
    w.host.SpawnRoom(6, 3, 1);
    w.guest.SpawnRoom(6, 3, 2);
    w.Move(Player::Host, 6);
    w.Move(Player::Guest, 6);
    w.Run(1000);
    CHECK(w.host.es.Stats().deathsSent == 0);
    auto& [k, hu] = *w.host.units.begin();
    hu.s.hp = 0;
    EnemyApply ignored;
    w.host.es.Update(w.Now() + 100, w.host.out, ignored);
    CHECK(w.host.es.Stats().deathsSent == 1);
    w.Run(500);
    EnemyState t;
    CHECK(w.guest.es.Sample(w.guest.units[k].s.id, w.Now(), t) == PuppetStatus::Dying);
}

// Spawn mismatch: the owner has a unit the guest lacks, the guest has one the owner lacks, and one
// slot has another type. Also: a child the owner creates later shows up in a new roster.
void TestSpawnMismatch()
{
    World w(3);
    w.host.SpawnRoom(10, 4, 1);
    w.guest.SpawnRoom(10, 4, 2);
    w.guest.units.erase(EnemyNetId::Arranged(10, 201).Key());            // missing on the guest
    EnemyState extra = MakeState(10, 250);                                 // extra on the guest
    w.guest.units[extra.id.Key()].s = extra;
    w.guest.units[EnemyNetId::Arranged(10, 202).Key()].s.type = 0x2C;     // another type
    w.Move(Player::Host, 10);
    w.Move(Player::Guest, 10);
    w.Run(500);
    std::vector<LocalEnemy> local;
    for (auto& [k, u] : w.guest.units)
        local.push_back(LocalEnemy{u.s.id, u.s.type});
    RosterCheck c = w.guest.es.CompareRoster(local);
    CHECK(c.haveRoster);
    CHECK(c.missingLocally.size() == 1 && c.missingLocally[0].id.slot == 201);
    CHECK(c.extraLocally.size() == 1 && c.extraLocally[0].id.slot == 250);
    CHECK(c.typeMismatch.size() == 1 && c.typeMismatch[0].id.slot == 202);

    // The owner's Marcus makes a child: a new roster.
    int before = w.guest.rosterChanges;
    Peer::Unit child;
    child.s = MakeState(10, 0);
    child.s.id = EnemyNetId::Child(10, 200, 0x45, 1);
    child.s.type = 0x45;
    child.vel[0] = 0.01f;
    w.host.units[child.s.id.Key()] = child;
    w.Run(500);
    CHECK(w.guest.rosterChanges == before + 1);
    RosterCheck c2 = w.guest.es.CompareRoster(local);
    CHECK(c2.missingLocally.size() == 2);
    EnemyState t;
    CHECK(w.guest.es.Sample(child.s.id, w.Now(), t) == PuppetStatus::Drive && t.type == 0x45);

    // Not in the room or no roster: nothing to compare.
    EnemySync lone;
    CHECK(!lone.CompareRoster(local).haveRoster);
}

// The host leaves the shared room mid-fight: the guest takes over from the host's EnemyHandoff,
// including a hit the host never applied.
void TestHandoffHostLeaves(double loss, uint32_t seed)
{
    World w(seed);
    w.loss = loss;
    w.jitterMs = loss > 0 ? 20 : 0;
    w.host.SpawnRoom(10, 5, 1);
    w.guest.SpawnRoom(10, 5, 2);
    w.Move(Player::Host, 10);
    w.Move(Player::Guest, 10);
    w.Run(1000);
    uint32_t k = EnemyNetId::Arranged(10, 203).Key();
    int16_t hp = w.host.units[k].s.hp;

    // The guest fires, and in the same frame the host walks out (it never sees the hit as owner).
    w.guest.Shoot(k);
    w.Flush(1);
    w.host.SetRoom(Player::Host, 20, w.Now());
    w.host.room = 20;
    auto hostLast = w.host.units; // the units as the host left them
    w.host.units.clear();
    w.host.SpawnRoom(20, 2, 1);
    w.Flush(0);
    w.Run(200);
    w.guest.SetRoom(Player::Host, 20, w.Now()); // PlayerRoom arrived
    w.Run(1500);

    CHECK(w.host.es.Mode() == RoomMode::Owner); // alone in room 20
    CHECK(w.guest.es.Mode() == RoomMode::Owner);
    CHECK(w.guest.takeovers == 1);
    CHECK(w.guest.takeoversFromHandoff == 1);
    CHECK(w.host.es.Stats().handoffsSent == 1);
    // The hit is applied exactly once, on whichever PC owned the enemy when it arrived.
    int applied = w.host.es.Stats().hitsApplied + static_cast<int>(w.guest.es.Stats().hitsReplayed);
    CHECK(applied == 1);
    CHECK(w.guest.units[k].s.hp == hp - 10);
    CHECK(w.guest.es.UnackedHits() == 0);
    // The guest's units continued from the host's final states (positions within one frame).
    for (auto& [key, u] : hostLast)
    {
        CHECK(w.guest.units.count(key) == 1);
        CHECK(w.guest.units[key].s.pos[0] > u.s.pos[0]); // moving on under the guest's AI
    }
    // Takeover actions from the handed-over states.
    CHECK(!w.guest.lastTakeovers.empty() && w.guest.lastTakeovers[0].states.size() == 5);
    // The host doesn't send batches for room 20 (the guest isn't there).
    uint32_t sent = w.host.es.Stats().batchesSent;
    w.Run(500);
    CHECK(w.host.es.Stats().batchesSent == sent);
}

// The guest is alone in its room (owner); the host walks in: the host waits for the guest's
// EnemyHandoff, takes over, and the guest's units become puppets.
void TestHandoffHostEnters(double loss, uint32_t seed)
{
    World w(seed);
    w.loss = loss;
    w.host.SpawnRoom(5, 1, 1);
    w.Move(Player::Host, 5);
    w.guest.SpawnRoom(30, 6, 2);
    w.Move(Player::Guest, 30);
    CHECK(w.guest.es.Mode() == RoomMode::Owner);
    w.Run(1000); // the guest's AI moves its units
    // Host enters room 30; its units are fresh spawns with its own rolls.
    w.host.SpawnRoom(30, 6, 1);
    w.host.SetRoom(Player::Host, 30, w.Now());
    w.host.room = 30;
    CHECK(w.host.es.Mode() == RoomMode::AwaitingHandoff);
    uint32_t k = EnemyNetId::Arranged(30, 202).Key();
    float hostPosBefore = w.host.units[k].s.pos[0];
    w.Flush(0);
    w.Run(100);
    CHECK(w.host.units[k].s.pos[0] == hostPosBefore); // held while waiting
    w.guest.SetRoom(Player::Host, 30, w.Now());
    CHECK(w.guest.es.Mode() == RoomMode::Puppet);
    CHECK(w.guest.becamePuppet == 1);
    w.Run(1500);
    CHECK(w.host.es.Mode() == RoomMode::Owner);
    CHECK(w.host.takeovers == 1);
    CHECK(w.host.takeoversFromHandoff == (loss == 0 ? 1 : w.host.takeoversFromHandoff));
    for (auto& [key, u] : w.host.units)
    {
        CHECK(u.s.hp == w.guest.units[key].s.hp);         // the guest's rolls won
        CHECK(u.s.variant == w.guest.units[key].s.variant);
    }
    float worst = 0, best = 0;
    CHECK(PuppetsFollow(w, worst, best));
}

// The glue's order: SetRoom, then Update, then the apply (ApplyAll) in the same frame. The guest's hand-off came
// before the host's own SetRoom (kept), so the takeover is made by that SetRoom: Update must not send a batch before
// the takeover is written, or it sends the host's fresh spawns (sh15, 16 Dec 2026: a dead crawler sent alive).
void TestNoBatchBeforeTakeoverWritten()
{
    World w(7);
    w.host.SpawnRoom(5, 1, 1);
    w.Move(Player::Host, 5);
    w.guest.SpawnRoom(30, 2, 2);
    w.Move(Player::Guest, 30);
    w.Run(500);
    uint32_t k = EnemyNetId::Arranged(30, 201).Key();
    w.guest.units[k].s.hp = -1; // the guest killed it
    w.guest.units[k].s.state |= kStateDead;
    w.Run(200);
    // The guest learns that the host is in room 30 first: its hand-off reaches the host before the host's own room change.
    w.guest.SetRoom(Player::Host, 30, w.Now());
    CHECK(w.guest.es.Mode() == RoomMode::Puppet);
    w.Flush(1);
    w.Run(100);
    // The host's room load: fresh units (alive), then its SetRoom, Update and only then the apply.
    w.host.SpawnRoom(30, 2, 1);
    w.host.room = 30;
    CHECK(w.host.units[k].s.hp > 0);
    EnemyApply a;
    w.host.es.SetRoom(Player::Host, 30, w.Now(), w.host.out, a);
    CHECK(a.takeovers.size() == 1 && a.takeovers[0].fromHandoff);
    CHECK(w.host.es.Mode() == RoomMode::Owner);
    uint32_t batches = w.host.es.Stats().batchesSent;
    w.host.es.Update(w.Now(), w.host.out, a);
    CHECK(w.host.es.Stats().batchesSent == batches); // held: the units aren't the takeover's yet
    w.host.Apply(a);
    CHECK(w.host.units[k].s.hp == -1);
    EnemyApply b;
    w.host.es.Update(w.Now() + 16, w.host.out, b);
    CHECK(w.host.es.Stats().batchesSent == batches + 1); // the next frame sends, from the written states
    w.Flush(0);
    w.Run(300);
    EnemyState t;
    CHECK(w.guest.es.Sample(EnemyNetId::Arranged(30, 201), w.Now(), t) == PuppetStatus::Dying);
    CHECK(t.hp == -1);
}

// The new owner never gets EnemyHandoff (it was lost with the connection): it takes over from the
// last batch after handoffWaitMs; and a disconnect makes every puppet ours at once.
void TestHandoffTimeoutAndDisconnect()
{
    EnemySyncConfig cfg;
    cfg.self = Player::Guest;
    EnemySync es(cfg);
    EnemyOutbox out;
    EnemyApply apply;
    es.SetRoom(Player::Host, 10, 0, out, apply);
    es.SetRoom(Player::Guest, 10, 0, out, apply);
    EnemyRoomBatch b;
    b.room = 10;
    b.seq = 1;
    b.timeMs = 100;
    b.hitAck = 0;
    b.states = {MakeState(10, 1), MakeState(10, 2)};
    es.OnMessage(BatchMessageType(0), Encode(b), 120, apply, out);
    combat::EnemyHit hit;
    hit.target = EnemyNetId::Arranged(10, 1);
    es.SendEnemyHit(hit, out);
    es.SendEnemyHit(hit, out);
    b.seq = 2;
    b.timeMs = 150;
    b.hitAck = 1; // the first hit was applied
    es.OnMessage(BatchMessageType(0), Encode(b), 170, apply, out);
    CHECK(es.UnackedHits() == 1);
    es.SetRoom(Player::Host, 11, 200, out, apply);
    CHECK(es.Mode() == RoomMode::AwaitingHandoff);
    es.Update(1100, out, apply);
    CHECK(apply.takeovers.empty());
    es.Update(1200, out, apply);
    CHECK(apply.takeovers.size() == 1);
    CHECK(!apply.takeovers[0].fromHandoff && apply.takeovers[0].states.size() == 2);
    CHECK(apply.takeovers[0].unackedHits.size() == 1 && apply.takeovers[0].unackedHits[0].seq == 2);
    CHECK(es.Mode() == RoomMode::Owner && es.Stats().takeoverTimeouts == 1);

    // The EnemyHandoff came before our own SetRoom saw the owner leave: kept, used at once.
    EnemySync es2(cfg);
    apply.Clear();
    es2.SetRoom(Player::Host, 10, 0, out, apply);
    es2.SetRoom(Player::Guest, 10, 0, out, apply);
    EnemyHandoff h;
    h.room = 10;
    h.states = {MakeState(10, 7)};
    es2.OnMessage(static_cast<uint16_t>(EnemyMessage::Handoff), Encode(h), 100, apply, out);
    CHECK(es2.Mode() == RoomMode::Puppet && apply.takeovers.empty());
    es2.SetRoom(Player::Host, 11, 120, out, apply);
    CHECK(es2.Mode() == RoomMode::Owner && apply.takeovers.size() == 1 && apply.takeovers[0].fromHandoff);

    // Disconnect: the puppets of the local room are ours.
    EnemySync es3(cfg);
    apply.Clear();
    es3.SetRoom(Player::Host, 10, 0, out, apply);
    es3.SetRoom(Player::Guest, 10, 0, out, apply);
    es3.OnMessage(BatchMessageType(0), Encode(b), 170, apply, out);
    es3.OnDisconnect(300, apply);
    CHECK(es3.Mode() == RoomMode::Owner && apply.takeovers.size() == 1 && apply.takeovers[0].states.size() == 2);
    CHECK(es3.PeerRoom() == kNoRoom);
}

// Review finding 4: rooms past the table are refused; the maps fed by messages stay bounded.
void TestBoundedMaps()
{
    // Every enemy decoder refuses a room id outside the game's rooms (kNoRoom included).
    for (uint16_t room : {static_cast<uint16_t>(sync::kRoomCount), static_cast<uint16_t>(1000), kNoRoom})
    {
        EnemyHandoff h;
        h.room = room;
        EnemyHandoff h2;
        CHECK(!Decode(Encode(h), h2));
        EnemySpawnInfo si;
        si.room = room;
        EnemySpawnInfo si2;
        CHECK(!Decode(Encode(si), si2));
        EnemySpawnRequest sr{room};
        EnemySpawnRequest sr2;
        CHECK(!Decode(Encode(sr), sr2));
        EnemyDied dd{MakeState(room, 3)};
        EnemyDied dd2;
        CHECK(!Decode(Encode(dd), dd2));
        EnemyRoomBatch b;
        b.room = room;
        b.states = {MakeState(room, 1)};
        EnemyRoomBatch b2;
        CHECK(!Decode(Encode(b), b2));
    }

    // Hand-offs for rooms we aren't in: at most kMaxPendingHandoffs kept, and old ones expire.
    EnemySyncConfig cfg;
    cfg.self = Player::Guest;
    EnemySync es(cfg);
    EnemyOutbox out;
    EnemyApply apply;
    es.SetRoom(Player::Host, 10, 0, out, apply);
    es.SetRoom(Player::Guest, 10, 0, out, apply);
    for (uint16_t room = 0; room < sync::kRoomCount; room++)
    {
        EnemyHandoff h;
        h.room = room == 10 ? 11 : room;
        h.states = {MakeState(h.room, 1)};
        CHECK(es.OnMessage(static_cast<uint16_t>(EnemyMessage::Handoff), Encode(h), 100 + room, apply, out));
    }
    CHECK(es.PendingHandoffCount() <= 8 && es.PendingHandoffCount() > 0);
    EnemyHandoff late;
    late.room = 20;
    late.states = {MakeState(20, 1)};
    es.OnMessage(static_cast<uint16_t>(EnemyMessage::Handoff), Encode(late), 100000, apply, out);
    CHECK(es.PendingHandoffCount() == 1); // the rest expired

    // Remote enemies: at most kMaxBatchEnemies, however many ids the batches name.
    EnemySync p(cfg);
    p.SetRoom(Player::Host, 7, 0, out, apply);
    p.SetRoom(Player::Guest, 7, 0, out, apply);
    for (uint32_t i = 0; i < 40; i++)
    {
        EnemyRoomBatch b;
        b.room = 7;
        b.seq = i + 1;
        b.timeMs = i * 50;
        for (uint16_t k = 0; k < 10; k++)
            b.states.push_back(MakeState(7, static_cast<uint16_t>(i * 10 + k)));
        p.OnMessage(BatchMessageType(0), Encode(b), 1000 + i * 50, apply, out);
    }
    CHECK(p.RemoteCount() == kMaxBatchEnemies);
}

// Review S10: a reliable EnemyDied that arrives after the enemy got back up doesn't make it die again;
// in the other order (the death first) it does.
void TestLateDeath()
{
    EnemySyncConfig cfg;
    cfg.self = Player::Guest;
    EnemyNetId id = EnemyNetId::Arranged(7, 3);
    auto batch = [](uint32_t seq, int16_t hp) {
        EnemyRoomBatch b;
        b.room = 7;
        b.seq = seq;
        b.timeMs = seq * 50;
        EnemyState s = MakeState(7, 3);
        s.hp = hp;
        if (hp <= 0)
            s.state |= kStateDead;
        b.states = {s};
        return Encode(b);
    };
    EnemyState dead = MakeState(7, 3);
    dead.hp = 0;
    dead.state |= kStateDead;
    // Order 1: batch 5 dead is lost, batch 6 alive (got back up), then the reliable Died (seq 5).
    {
        EnemySync es(cfg);
        EnemyOutbox out;
        EnemyApply apply;
        es.SetRoom(Player::Host, 7, 0, out, apply);
        es.SetRoom(Player::Guest, 7, 0, out, apply);
        es.OnMessage(BatchMessageType(0), batch(4, 10), 1000, apply, out);
        es.OnMessage(BatchMessageType(0), batch(6, 10), 1100, apply, out);
        apply.Clear();
        CHECK(es.OnMessage(static_cast<uint16_t>(EnemyMessage::Died), Encode(EnemyDied{dead, 5}), 1150, apply, out));
        EnemyState got;
        CHECK(apply.deaths.empty() && es.Stats().deathsStale == 1);
        CHECK(es.Sample(id, 5000, got) == PuppetStatus::Drive && got.hp == 10);
    }
    // Order 2: the Died (seq 5) before any newer state: the puppet dies.
    {
        EnemySync es(cfg);
        EnemyOutbox out;
        EnemyApply apply;
        es.SetRoom(Player::Host, 7, 0, out, apply);
        es.SetRoom(Player::Guest, 7, 0, out, apply);
        es.OnMessage(BatchMessageType(0), batch(4, 10), 1000, apply, out);
        apply.Clear();
        CHECK(es.OnMessage(static_cast<uint16_t>(EnemyMessage::Died), Encode(EnemyDied{dead, 5}), 1050, apply, out));
        EnemyState got;
        CHECK(apply.deaths.size() == 1 && es.Stats().deathsStale == 0);
        CHECK(es.Sample(id, 5000, got) == PuppetStatus::Dying);
        // And batch 6 alive afterwards revives it, as before.
        es.OnMessage(BatchMessageType(0), batch(6, 10), 1100, apply, out);
        CHECK(es.Stats().revived == 1 && es.Sample(id, 5000, got) == PuppetStatus::Drive);
    }
}

// Owner-side dedupe: the same EnemyHit seq twice, PlayerHit repeats, and a hit for a room this PC
// doesn't run.
void TestDedupe()
{
    EnemySyncConfig cfg;
    cfg.self = Player::Host;
    EnemySync es(cfg);
    EnemyOutbox out;
    EnemyApply apply;
    es.SetRoom(Player::Host, 10, 0, out, apply);
    es.SetRoom(Player::Guest, 10, 0, out, apply);
    combat::EnemyHit hit;
    hit.seq = 1;
    hit.attacker = kBilly;
    hit.target = EnemyNetId::Arranged(10, 1);
    auto bytes = combat::Encode(hit);
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::EnemyHit), bytes, 10, apply, out);
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::EnemyHit), bytes, 11, apply, out);
    CHECK(apply.enemyHits.size() == 1 && es.Stats().hitsDuplicate == 1);
    hit.seq = 2;
    hit.target = EnemyNetId::Arranged(20, 1); // the guest's room, not ours
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::EnemyHit), combat::Encode(hit), 12, apply, out);
    CHECK(apply.enemyHits.size() == 2);
    CHECK(es.Stats().hitsMisrouted == 0); // room 20: nobody's in it, so the host runs it
    CHECK(es.AiOwner(20) == Player::Host);

    combat::PlayerHit ph;
    ph.seq = 5;
    ph.target = kRebecca;
    auto pb = combat::Encode(ph);
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::PlayerHit), pb, 13, apply, out);
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::PlayerHit), pb, 14, apply, out);
    CHECK(apply.playerHits.size() == 1 && es.Stats().playerHitsDuplicate == 1);
    ph.seq = 6;
    ph.target = kBilly; // not our character
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::PlayerHit), combat::Encode(ph), 15, apply, out);
    CHECK(apply.playerHits.size() == 1);

    combat::PlayerDied pd;
    pd.character = kBilly;
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::PlayerDied), combat::Encode(pd), 16, apply, out);
    combat::GameOver go;
    es.OnMessage(static_cast<uint16_t>(combat::CombatMessage::GameOver), combat::Encode(go), 16, apply, out);
    CHECK(apply.playerDied.size() == 1 && apply.gameOver.size() == 1);

    // The guest's PC doesn't run room 10: a hit sent there is misrouted (the sender replays it).
    EnemySyncConfig gc;
    gc.self = Player::Guest;
    EnemySync g(gc);
    g.SetRoom(Player::Host, 10, 0, out, apply);
    g.SetRoom(Player::Guest, 10, 0, out, apply);
    apply.Clear();
    hit.seq = 3;
    hit.target = EnemyNetId::Arranged(10, 1);
    g.OnMessage(static_cast<uint16_t>(combat::CombatMessage::EnemyHit), combat::Encode(hit), 20, apply, out);
    CHECK(apply.enemyHits.empty() && g.Stats().hitsMisrouted == 1);
}

void TestMalformed()
{
    EnemySync es;
    EnemyOutbox out;
    EnemyApply apply;
    std::mt19937 rng(5);
    for (int i = 0; i < 3000; i++)
    {
        uint16_t type = static_cast<uint16_t>(0x1C0 + rng() % 0x40);
        std::vector<uint8_t> data(rng() % 200);
        for (auto& b : data)
            b = static_cast<uint8_t>(rng());
        es.OnMessage(type, data, static_cast<uint32_t>(i), apply, out);
    }
    // Empty payloads of the known messages are refused; reserved ids are ignored.
    for (uint16_t type : {uint16_t(0x1C0), uint16_t(0x1C8), uint16_t(0x1C9), uint16_t(0x1CA), uint16_t(0x1CB), uint16_t(0x1D0),
                          uint16_t(0x1D1), uint16_t(0x1D2), uint16_t(0x1D3), uint16_t(0x1D4), uint16_t(0x1D5)})
        CHECK(!es.OnMessage(type, nullptr, 0, 0, apply, out));
    CHECK(es.OnMessage(0x1E0, nullptr, 0, 0, apply, out));
    CHECK(!es.OnMessage(0x100, nullptr, 0, 0, apply, out));
}

void TestLeechPieces()
{
    LeechPieces m;
    m.room = 0x63; // a real room (decoders refuse ids past kRoomCount)
    m.slot = 42;
    for (int i = 0; i < 18; i++)
    {
        LeechPiece p;
        p.state = static_cast<uint32_t>(i % 8);
        p.flags = 0x201u + static_cast<uint32_t>(i);
        for (int k = 0; k < 12; k++)
            p.m[k] = static_cast<float>(i * 100 + k) * 0.5f;
        m.pieces.push_back(p);
    }
    m.ownerMs = 0xBEEF;
    auto bytes = Encode(m);
    CHECK(bytes.size() == 8 + 18 * kLeechPieceSize);
    CHECK(bytes.size() <= net::kMaxUnreliableSize);
    CHECK(bytes[6] == 0xEF && bytes[7] == 0xBE); // the owner's clock stamp (M12)
    LeechPieces back = RoundTrip(m);
    CHECK(back.room == m.room && back.slot == m.slot && back.pieces == m.pieces && back.ownerMs == 0xBEEF);

    // One piece is fine; none, or more than 18, is refused (the count is read before the pieces).
    LeechPieces one{5, 7, {m.pieces[3]}};
    CHECK(RoundTrip(one).pieces.size() == 1);
    LeechPieces bad;
    auto none = Encode(LeechPieces{5, 7, {}});
    CHECK(!Decode(none, bad));
    LeechPieces many = m;
    many.pieces.push_back(m.pieces[0]);
    CHECK(!Decode(Encode(many), bad));
    auto big = bytes;
    big[4] = 0xFF; // claims 255 pieces, carries 18
    CHECK(!Decode(big, bad));
    big[4] = 19;
    CHECK(!Decode(big, bad));
    // A bad room or slot, an out-of-range state or a non-finite float is refused.
    LeechPieces noRoom = m;
    noRoom.room = kNoRoom;
    CHECK(!Decode(Encode(noRoom), bad));
    LeechPieces badSlot = m;
    badSlot.slot = kArrangeSlots;
    CHECK(!Decode(Encode(badSlot), bad));
    LeechPieces badState = m;
    badState.pieces[17].state = kLeechPieceMaxState + 1;
    CHECK(!Decode(Encode(badState), bad));
    LeechPieces nan = m;
    nan.pieces[9].m[11] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!Decode(Encode(nan), bad));
    nan.pieces[9].m[11] = std::numeric_limits<float>::infinity();
    CHECK(!Decode(Encode(nan), bad));
    // Every truncation is refused, and random bytes never crash.
    for (size_t n = 0; n < bytes.size(); n++)
        CHECK(!Decode(bytes.data(), n, bad));
    std::mt19937 rng(9);
    for (int i = 0; i < 2000; i++)
    {
        std::vector<uint8_t> data(rng() % 1200);
        for (auto& b : data)
            b = static_cast<uint8_t>(rng());
        LeechPieces r;
        if (Decode(data, r))
            CHECK(!r.pieces.empty() && r.pieces.size() <= kLeechPieces);
    }
    // EnemySync leaves 0x1CC to the glue (an enemy id it ignores).
    EnemySync es;
    EnemyOutbox out;
    EnemyApply apply;
    CHECK(es.OnMessage(static_cast<uint16_t>(EnemyMessage::LeechPieces), bytes, 0, apply, out));
}

void TestBossState()
{
    BossState m;
    m.room = 165;
    m.slot = 3;
    m.type = 0x47;
    m.words = {0x8060u, 9u, 2u};
    m.ownerMs = 0x1234;
    auto bytes = Encode(m);
    CHECK(bytes.size() == 8 + 3 * 4);
    BossState back = RoundTrip(m);
    CHECK(back.room == m.room && back.slot == m.slot && back.type == m.type && back.words == m.words && back.ownerMs == 0x1234);
    BossState bad;
    // No words, more than 8, a bad room or slot, or a count past the payload is refused.
    CHECK(!Decode(Encode(BossState{165, 3, 0x47, {}}), bad));
    CHECK(!Decode(Encode(BossState{165, 3, 0x47, std::vector<uint32_t>(9, 1u)}), bad));
    CHECK(Decode(Encode(BossState{165, 3, 0x47, std::vector<uint32_t>(8, 1u)}), bad) && bad.words.size() == 8);
    CHECK(!Decode(Encode(BossState{kNoRoom, 3, 0x47, {1u}}), bad));
    CHECK(!Decode(Encode(BossState{165, kArrangeSlots, 0x47, {1u}}), bad));
    auto big = bytes;
    big[5] = 4;
    CHECK(!Decode(big, bad));
    for (size_t n = 0; n < bytes.size(); n++)
        CHECK(!Decode(bytes.data(), n, bad));
    // EnemySync leaves 0x1CD to the glue.
    EnemySync es;
    EnemyOutbox out;
    EnemyApply apply;
    CHECK(es.OnMessage(static_cast<uint16_t>(EnemyMessage::BossState), bytes, 0, apply, out));
}

// Both in one room, the host owns it. The host starts spectating: the guest (who plays) takes the
// AI over from the host's hand-off; when the host plays again, the room goes back to it.
void TestSpectatorHandsOver()
{
    World w(7);
    w.host.SpawnRoom(10, 4, 1);
    w.guest.SpawnRoom(10, 4, 2);
    w.Move(Player::Host, 10);
    w.Move(Player::Guest, 10);
    w.Run(1000);
    CHECK(w.host.es.Mode() == RoomMode::Owner);
    CHECK(w.guest.es.Mode() == RoomMode::Puppet);
    uint32_t k = EnemyNetId::Arranged(10, 202).Key();
    // The host spectates: it knows at once, the guest from the next PlayerState.
    {
        EnemyApply a;
        w.host.es.SetSpectating(Player::Host, true, w.Now(), w.host.out, a);
        w.host.Apply(a);
    }
    CHECK(w.host.es.Mode() == RoomMode::Puppet);
    CHECK(w.host.es.Stats().handoffsSent == 1);
    w.Flush(0);
    w.Run(50);
    {
        EnemyApply a;
        w.guest.es.SetSpectating(Player::Host, true, w.Now(), w.guest.out, a);
        w.guest.Apply(a);
    }
    w.Run(500);
    CHECK(w.guest.es.Mode() == RoomMode::Owner);
    CHECK(w.guest.takeovers == 1 && w.guest.takeoversFromHandoff == 1);
    CHECK(w.guest.es.RunsAi(10) && !w.host.es.RunsAi(10));
    // The guest's own hit is applied locally now (no round trip); the host's would go to the guest.
    CHECK(w.guest.es.RouteEnemyHit(w.guest.units[k].s.id, Actor::LocalPlayer) == HitRoute::ApplyLocal);
    CHECK(w.host.es.RouteEnemyHit(w.host.units[k].s.id, Actor::LocalPlayer) == HitRoute::SendToOwner);
    w.Run(500);
    // The host's puppets follow the guest's units.
    for (auto& [key, u] : w.guest.units)
        CHECK(std::fabs(w.host.units[key].s.pos[0] - u.s.pos[0]) < 50.0f);
    // A spectating player that is alone in a room still runs it (nobody else to give it to).
    CHECK(w.host.es.OwnerOf(99) == Player::Host);
    // The host plays again: the room goes back to it.
    {
        EnemyApply a;
        w.host.es.SetSpectating(Player::Host, false, w.Now(), w.host.out, a);
        w.host.Apply(a);
    }
    CHECK(w.host.es.Mode() == RoomMode::AwaitingHandoff);
    w.Run(50);
    {
        EnemyApply a;
        w.guest.es.SetSpectating(Player::Host, false, w.Now(), w.guest.out, a);
        w.guest.Apply(a);
    }
    CHECK(w.guest.es.Mode() == RoomMode::Puppet);
    w.Run(1500);
    CHECK(w.host.es.Mode() == RoomMode::Owner);
    CHECK(w.host.es.Stats().spectateMoves == 2 && w.guest.es.Stats().spectateMoves == 2);
}

// The guest runs the shared room's AI (the host spectates) and reloads its game from the host's save
// record (a hard resync): its units come back in their spawn state, and take the live states it kept.
void TestReloadKeepsLiveStates()
{
    World w(11);
    w.host.SpawnRoom(10, 3, 1);
    w.guest.SpawnRoom(10, 3, 2);
    w.Move(Player::Host, 10);
    w.Move(Player::Guest, 10);
    w.Run(500);
    for (auto* p : {&w.host, &w.guest})
    {
        EnemyApply a;
        p->es.SetSpectating(Player::Host, true, w.Now(), p->out, a);
        p->Apply(a);
        w.Flush(p == &w.host ? 0 : 1);
    }
    w.Run(1000);
    CHECK(w.guest.es.Mode() == RoomMode::Owner);
    for (auto& [k, u] : w.guest.units)
    {
        u.s.routine = 1;
        u.s.sub = 2;
    }
    std::map<uint32_t, float> live;
    for (auto& [k, u] : w.guest.units)
        live[k] = u.s.pos[0];
    CHECK(w.guest.es.HoldForReload() == 3);
    // The load: units rebuilt from the record (routine 0, spawn position).
    for (auto& [k, u] : w.guest.units)
    {
        u.s.routine = 0;
        u.s.sub = 0;
        u.s.pos[0] = 0;
    }
    int before = w.guest.takeoversFromHandoff;
    {
        EnemyApply a;
        CHECK(w.guest.es.ResumeAfterReload(w.Now(), a));
        w.guest.Apply(a);
    }
    CHECK(w.guest.takeoversFromHandoff == before + 1);
    CHECK(w.guest.es.Mode() == RoomMode::Owner);
    for (auto& [k, u] : w.guest.units)
    {
        CHECK(u.s.routine == 1 && u.s.sub == 2);
        CHECK(u.s.pos[0] == live[k]);
        CHECK(ChooseTakeoverAction(u.s).setAction);
    }
    // Once only.
    {
        EnemyApply a;
        CHECK(!w.guest.es.ResumeAfterReload(w.Now(), a));
        CHECK(a.takeovers.empty());
    }
    // A puppet keeps nothing (the owner's batches drive its units), and kept states of another room
    // are dropped.
    CHECK(w.host.es.HoldForReload() == 0);
    CHECK(w.guest.es.HoldForReload() == 3);
    w.Move(Player::Guest, 11);
    {
        EnemyApply a;
        CHECK(!w.guest.es.ResumeAfterReload(w.Now(), a));
        CHECK(a.takeovers.empty());
    }
}

// A guest rejoins while the host spectates in a room whose AI the host ran alone: the guest's new sync
// learns the host's room before its own (EnemyOnPlayable), so it waits for the host's hand-off and its
// record-built units take the host's live states.
void TestRejoinTakesHostUnits()
{
    World w(13);
    w.host.SpawnRoom(10, 2, 1);
    w.guest.SpawnRoom(10, 2, 2);
    for (auto* p : {&w.host, &w.guest})
    {
        EnemyApply a;
        p->es.SetSpectating(Player::Host, true, w.Now(), p->out, a);
        p->Apply(a);
    }
    w.host.SetRoom(Player::Host, 10, w.Now());
    w.Run(200);
    CHECK(w.host.es.Mode() == RoomMode::Owner);
    for (auto& [k, u] : w.host.units)
        u.s.routine = 1;
    // The guest's first frame: the host's room first, then its own.
    w.guest.SetRoom(Player::Host, 10, w.Now());
    w.guest.SetRoom(Player::Guest, 10, w.Now());
    CHECK(w.guest.es.Mode() == RoomMode::AwaitingHandoff);
    w.Flush(1);
    w.Run(50);
    w.host.SetRoom(Player::Guest, 10, w.Now());
    CHECK(w.host.es.Mode() == RoomMode::Puppet);
    w.Flush(0);
    w.Run(300);
    CHECK(w.guest.es.Mode() == RoomMode::Owner);
    CHECK(w.guest.takeoversFromHandoff == 1);
    for (auto& [k, u] : w.guest.units)
        CHECK(u.s.routine == 1);
}

// LeechPieces / BossState are played back on the owner's clock with the puppets' delay (M11, M12).
void TestDelayedLatest()
{
    DelayedLatest<int> q;
    uint32_t age = 0;
    CHECK(q.At(1000) == nullptr);
    q.Push(1, 1000);
    // Nothing sent at or before the playback time yet: nothing (M11 gave the oldest, ahead of the body).
    CHECK(q.At(990) == nullptr && q.Size() == 1);
    CHECK(*q.At(1000, &age) == 1 && age == 0);
    q.Push(2, 1033);
    q.Push(3, 1066);
    q.Push(4, 1100);
    // Playback time 1040: the newest sent at or before it, 2.
    CHECK(*q.At(1040, &age) == 2 && age == 7);
    CHECK(q.Size() == 3);
    CHECK(*q.At(1099) == 3);
    CHECK(*q.At(1100) == 4 && q.Size() == 1);
    // A reordered or repeated entry is dropped.
    q.Push(9, 1050);
    q.Push(9, 1100);
    CHECK(q.Size() == 1 && *q.At(2000) == 4);
    // Bounded.
    for (int i = 0; i < 200; i++)
        q.Push(i, 3000 + i);
    CHECK(q.Size() == DelayedLatest<int>::kMax);
    // Clock wrap.
    DelayedLatest<int> w;
    w.Push(7, 0xFFFFFFF0u);
    w.Push(8, 0x10u);
    CHECK(*w.At(0xFFFFFFFFu) == 7);
    CHECK(*w.At(0x10u) == 8);
    // The 16-bit stamp, placed near this PC's estimate of the owner's clock (either side, and wrapping).
    CHECK(ExpandOwnerStamp(0x1234, 0x00051240u) == 0x00051234u);
    CHECK(ExpandOwnerStamp(0xFFF0, 0x00060010u) == 0x0005FFF0u);
    CHECK(ExpandOwnerStamp(0x0010, 0x0005FFF0u) == 0x00060010u);
    CHECK(ExpandOwnerStamp(0xFFF0, 0x00000010u) == 0xFFFFFFF0u);
    // The puppets' playback clock: none before the first batch.
    EnemySync es;
    uint32_t on = 0;
    CHECK(!es.OwnerNow(1000, on) && es.PlaybackDelayMs() == EnemySyncConfig{}.interpDelayMs);
}

// M13: a puppet that dies runs its own routines after the copy; CheckDyingPuppet keeps it on the
// owner's death (a local "get back up", a corpse at rest elsewhere), and Newest gives the owner's
// newest state with whether it is at rest.
// The first Dying frame of a puppet that may be dead here already (the guest's crawler corpses in sh15 when the host
// came in and took the room, 16 Dec 2026: they fell again from step 0).
void TestFirstDeathCopy()
{
    EnemyState owner = MakeState(206, 0x2C);
    owner.hp = -1;
    owner.routine = 4;
    owner.sub = 1;
    // Alive here: the death from its first step, as before (at rest or not).
    CHECK(FirstDeathCopy(120, owner, true) == FirstDeath::FromStart);
    CHECK(FirstDeathCopy(1, owner, false) == FirstDeath::FromStart);
    // Dead here already: the owner's corpse rests -> placed and driven; still falling -> its own death goes on.
    CHECK(FirstDeathCopy(-1, owner, true) == FirstDeath::Corpse);
    CHECK(FirstDeathCopy(0, owner, true) == FirstDeath::Corpse);
    CHECK(FirstDeathCopy(-20, owner, false) == FirstDeath::GoOn);
    // The owner's not dead (a stale report): nothing special.
    EnemyState up = owner;
    up.hp = 50;
    CHECK(FirstDeathCopy(-1, up, true) == FirstDeath::FromStart);
    // Dead by its state word alone counts as dead.
    EnemyState flagged = up;
    flagged.state |= kStateDead;
    CHECK(FirstDeathCopy(-1, flagged, true) == FirstDeath::Corpse);
}

void TestDyingPuppet()
{
    EnemyState owner = MakeState(7, 3);
    owner.hp = -1;
    owner.routine = 4;
    owner.sub = 3;
    owner.pos[0] = 3561;
    owner.pos[2] = 4065;
    float here[3] = {3561, 0, 3805};
    // Alive here only: copy the death again.
    CHECK(CheckDyingPuppet(owner, true, 10, 1, 10, here) == DyingFix::Recopy);
    CHECK(CheckDyingPuppet(owner, false, 10, 1, 10, here) == DyingFix::Recopy);
    // The same death sub-state, the owner's at rest 260 away: move the corpse.
    CHECK(CheckDyingPuppet(owner, true, -1, 4, 3, here) == DyingFix::SnapPosition);
    // Still falling on either PC, or the owner's still moving: leave it.
    CHECK(CheckDyingPuppet(owner, false, -1, 4, 3, here) == DyingFix::None);
    CHECK(CheckDyingPuppet(owner, true, -1, 2, 2, here) == DyingFix::None);
    // Still in another routine (the copy came before the owner's death routine): after 1.5 s at rest.
    CHECK(CheckDyingPuppet(owner, true, -7, 2, 5, here, 1000) == DyingFix::None);
    CHECK(CheckDyingPuppet(owner, true, -7, 2, 5, here, 1500) == DyingFix::Recopy);
    CHECK(CheckDyingPuppet(owner, false, -7, 2, 5, here, 5000) == DyingFix::None);
    // M14: in the live routine (1) at no life while the owner's left it: at once (a lunge after
    // tr06's Movie 8); while the owner's is still in routine 1 too (copied early), wait for it.
    CHECK(CheckDyingPuppet(owner, true, -1, 1, 13, here) == DyingFix::Recopy);
    EnemyState early = owner;
    early.routine = 1;
    early.sub = 5;
    CHECK(CheckDyingPuppet(early, true, -7, 1, 5, here, 0) != DyingFix::Recopy);
    // Close enough.
    float near[3] = {3561, 0, 4050};
    CHECK(CheckDyingPuppet(owner, true, -1, 4, 3, near) == DyingFix::None);
    // The owner's got back up: Sample drives it again, nothing to fix here.
    EnemyState up = owner;
    up.hp = 10;
    up.routine = 1;
    CHECK(CheckDyingPuppet(up, true, 10, 1, 10, here) == DyingFix::None);
    // M14: the same routine, but another motion for 1.5 s (a type 0x51 corpse looping 0x0C, the
    // owner's resting in 0x16): settle it on the owner's state. Not before, and not while a routine
    // differs (Recopy first).
    CHECK(CheckDyingPuppet(owner, true, -1, 4, 3, near, 0, 1000) == DyingFix::None);
    CHECK(CheckDyingPuppet(owner, true, -1, 4, 3, near, 0, 1500) == DyingFix::Settle);
    CHECK(CheckDyingPuppet(owner, true, -1, 4, 2, here, 0, 1500) == DyingFix::Settle);
    CHECK(CheckDyingPuppet(owner, true, -7, 1, 5, here, 1500, 1500) == DyingFix::Recopy);
    CHECK(CheckDyingPuppet(owner, false, -1, 4, 3, here, 0, 5000) == DyingFix::None);
    CHECK(CheckDyingPuppet(up, true, -1, 4, 3, here, 0, 5000) == DyingFix::None);
    // Dec 2026: a Recopy into the death routine the owner's has just entered starts it at sub 0 here (a zombie's
    // blood pool); one the owner's has been in for a while, or the same routine, is copied as it is.
    EnemyState justDead = owner;
    justDead.sub = 0;
    CHECK(RecopyFromRoutineStart(2, justDead, 0xFFFFFFFFu));
    CHECK(RecopyFromRoutineStart(2, owner, 100));
    CHECK(!RecopyFromRoutineStart(2, owner, kDeathRoutineFreshMs));
    CHECK(!RecopyFromRoutineStart(1, owner, 0xFFFFFFFFu));
    CHECK(!RecopyFromRoutineStart(4, justDead, 0));
    CHECK(!RecopyFromRoutineStart(2, up, 0));

    EnemySyncConfig cfg;
    cfg.self = Player::Guest;
    EnemySync es(cfg);
    EnemyOutbox out;
    EnemyApply apply;
    es.SetRoom(Player::Host, 7, 0, out, apply);
    es.SetRoom(Player::Guest, 7, 0, out, apply);
    EnemyNetId id = EnemyNetId::Arranged(7, 3);
    EnemyState got;
    bool rest = true;
    CHECK(!es.Newest(id, got, &rest));
    // Only a Died message: its state, not at rest (one sample).
    CHECK(es.OnMessage(static_cast<uint16_t>(EnemyMessage::Died), Encode(EnemyDied{owner}), 100, apply, out));
    CHECK(es.Newest(id, got, &rest) && got.hp == -1 && !rest);
    auto feed = [&](uint32_t seq, uint32_t t, float z) {
        EnemyRoomBatch b;
        b.room = 7;
        b.seq = seq;
        b.timeMs = t;
        EnemyState s = owner;
        s.pos[2] = z;
        b.states = {s};
        CHECK(es.OnMessage(BatchMessageType(0), Encode(b), t + 20, apply, out));
    };
    feed(1, 1000, 4000);
    feed(2, 1033, 4065);
    CHECK(es.Newest(id, got, &rest) && got.pos[2] == 4065 && !rest);
    feed(3, 1066, 4065);
    CHECK(es.Newest(id, got, &rest) && got.pos[2] == 4065 && rest);
    CHECK(es.Sample(id, 2000, got) == PuppetStatus::Dying);
}

// A puppet's last attacker on this PC (enemy_target.h): the killer's own PC gets its controlled unit,
// the other PC that player's puppet, so the kill counts once, for the player who made it.
// A spider on a wall: the puppet takes the owner's whole rotation; back on the floor, a turn about
// Y only (the tilt it had is cleared, dm00 Dec 2026).
void TestPuppetRotation()
{
    auto near = [](const float* a, std::initializer_list<float> b) {
        int i = 0;
        for (float v : b)
            if (std::fabs(a[i++] - v) > 2e-4f)
                return false;
        return true;
    };
    const float h = 0.70710678f;
    float q[4];
    int16_t rot[4];
    // On the floor (tilt under 0.02): from the yaw, w >= 0.
    float floor[4] = {-0.006f, 0.626f, 0.006f, 0.78f};
    PackRotation(floor, rot);
    PuppetRotation(rot, 1.5707963f, q);
    CHECK(near(q, {0, h, 0, h}));
    PuppetRotation(rot, -3.0f * 1.5707963f, q); // the same turn as +90 degrees
    CHECK(near(q, {0, h, 0, h}));
    // On a wall: the owner's quaternion, normalized, w >= 0.
    float wall[4] = {-0.004f, 0.014f, -h, h};
    PackRotation(wall, rot);
    CHECK(rot[2] == -23170 && rot[3] == 23170);
    PuppetRotation(rot, 0.5f, q);
    CHECK(near(q, {-0.004f, 0.014f, -h, h}));
    float wallNeg[4] = {0.004f, -0.014f, h, -h};
    PackRotation(wallNeg, rot);
    PuppetRotation(rot, 0.5f, q);
    CHECK(near(q, {-0.004f, 0.014f, -h, h}));
    // Nothing received (an all-zero rot): the yaw.
    int16_t none[4] = {};
    PuppetRotation(none, 0.0f, q);
    CHECK(near(q, {0, 0, 0, 1}));
    // Out of range or NaN components clamp.
    float bad[4] = {2.0f, std::nanf(""), -5.0f, 0};
    PackRotation(bad, rot);
    CHECK(rot[0] == 32767 && rot[1] == 0 && rot[2] == -32767 && rot[3] == 0);
    // Lerp the short way: q and -q are the same rotation.
    int16_t a[4] = {0, 0, 0, 32767}, b[4] = {0, 0, -23170, -23170}, mid[4];
    LerpRotation(a, b, 0.5f, mid);
    PuppetRotation(mid, 0.0f, q);
    CHECK(near(q, {0, 0, 0.38268343f, 0.92387953f}));
    LerpRotation(a, b, 0.0f, mid);
    CHECK(mid[3] == 32767 && mid[2] == 0);
}

void TestAttackerOnThisPc()
{
    CHECK(AttackerOnThisPc(kBilly, kBilly) == AttackerUnit::Local);
    CHECK(AttackerOnThisPc(kBilly, kRebecca) == AttackerUnit::Partner);
    CHECK(AttackerOnThisPc(kRebecca, kRebecca) == AttackerUnit::Local);
    CHECK(AttackerOnThisPc(kRebecca, kBilly) == AttackerUnit::Partner);
    CHECK(AttackerOnThisPc(kNoCharacter, kBilly) == AttackerUnit::None);
    CHECK(AttackerOnThisPc(kOtherAttacker, kRebecca) == AttackerUnit::None);
    CHECK(AttackerOnThisPc(7, kRebecca) == AttackerUnit::None);
    // A spider reported dead in its live routine waits; in its death routine, or another type, not.
    CHECK(DeathCopyWaits(0x34, 1));
    CHECK(!DeathCopyWaits(0x34, 2) && !DeathCopyWaits(0x34, 4) && !DeathCopyWaits(0x10, 1) && !DeathCopyWaits(0x35, 1));
}

// A Plague Crawler puppet's last attacker (+0x6A50): the reported killer, else any player of this PC, never NULL
// while one is there (its death at 0x43EC30 reads it; the guest crashed in sh2f, 16 Dec 2026).
void TestCrawlerHitBy()
{
    CHECK(KeepsHitBy(0x2C) && KeepsHitBy(0x2D) && KeepsHitBy(0x2E));
    CHECK(!KeepsHitBy(0x2B) && !KeepsHitBy(0x2F) && !KeepsHitBy(0x10) && !KeepsHitBy(0x34) && !KeepsHitBy(0x43));
    CHECK(HitByOnThisPc(AttackerUnit::Local, true, true) == AttackerUnit::Local);
    CHECK(HitByOnThisPc(AttackerUnit::Partner, true, true) == AttackerUnit::Partner);
    // No killer reported (a kill by something else, or no hit yet): our controlled unit.
    CHECK(HitByOnThisPc(AttackerUnit::None, true, true) == AttackerUnit::Local);
    // The killer's unit missing here: whichever is.
    CHECK(HitByOnThisPc(AttackerUnit::Partner, true, false) == AttackerUnit::Local);
    CHECK(HitByOnThisPc(AttackerUnit::Local, false, true) == AttackerUnit::Partner);
    CHECK(HitByOnThisPc(AttackerUnit::None, false, false) == AttackerUnit::None);
}

// An enemy this PC doesn't run as a puppet, outside its room, with no player of this PC in its scene (the
// other player's room loaded by a record, only the parked puppet there): its AI is held. In this PC's room,
// a puppet (the owner's states drive it), or with a player there, it runs as before.
void TestHoldAiWithoutPlayer()
{
    CHECK(HoldAiWithoutPlayer(false, false, false, false));  // the leech in pl18 on the guest in tr21
    CHECK(!HoldAiWithoutPlayer(true, false, false, false));  // a puppet: the owner's states drive it
    CHECK(!HoldAiWithoutPlayer(false, true, false, false));  // our room (our player parked: spectating)
    CHECK(!HoldAiWithoutPlayer(false, false, true, false));  // our player there (a scene not yet our room)
    CHECK(!HoldAiWithoutPlayer(false, false, false, true));  // the other player's unit there, not parked
    CHECK(!HoldAiWithoutPlayer(false, true, true, true));
    // Coming into the room the other player is in (the enemy sync's room is still the last one): held until the
    // hand-off; once the sync has the room (or with the other player elsewhere, or our player not there), not.
    CHECK(HoldAiEntering(false, false, true, true));
    CHECK(!HoldAiEntering(false, true, true, true));
    CHECK(!HoldAiEntering(false, false, true, false));
    CHECK(!HoldAiEntering(false, false, false, true));
    CHECK(!HoldAiEntering(true, false, true, true));
}
// A takeover after a walk-out: the target field and the forced bits that name the departed player (the partner's
// parked unit here) go to our player; nothing changes while the partner is still in the room or ours isn't.
void TestRetargetFromDeparted()
{
    TargetRule tyrant;
    CHECK(TargetRuleOf(0x38, tyrant) && TargetRuleOf(0x37, tyrant) && tyrant.word == 2 && tyrant.forced == 3 && tyrant.rebecca == 1);
    // We are Billy (char 5); the Tyrant locked on the departed Rebecca (attrC 1), its field on her parked unit.
    auto r = RetargetFromDeparted(true, tyrant, 0x1, 5, true, false, true);
    CHECK(r.field && r.drop == 0x1);
    // Locked on us: the bits stay; the field already ours.
    r = RetargetFromDeparted(true, tyrant, 0x2, 5, false, false, true);
    CHECK(!r.field && r.drop == 0);
    // The partner still in the room (a cut: its unit stays) or our player not there: nothing.
    r = RetargetFromDeparted(true, tyrant, 0x1, 5, true, true, true);
    CHECK(!r.field && r.drop == 0);
    r = RetargetFromDeparted(true, tyrant, 0x1, 5, true, false, false);
    CHECK(!r.field && r.drop == 0);
    // A class without forced bits (the Stinger): only the field. We are Rebecca (char 1), a zombie forced on Billy (& 4).
    r = RetargetFromDeparted(false, TargetRule{}, 0x1, 5, true, false, true);
    CHECK(r.field && r.drop == 0);
    TargetRule zombie;
    CHECK(TargetRuleOf(0x10, zombie));
    r = RetargetFromDeparted(true, zombie, 0x4 | 0x100, 1, false, false, true);
    CHECK(!r.field && r.drop == 0x4);
}
// FallGuard (enemy_fall.h): a dog standing, a spider dropping from the ceiling, a crow diving, a fall into nothing.
// The other player's shots replayed here: one at a time, paced, ended by the shooter's state.
void TestShotReplay()
{
    using combat::ShotReplay;
    using Action = ShotReplay::Action;
    ShotReplay r;
    combat::ShotFired s, out;
    s.weapon = 3;
    uint32_t f = 1000;
    CHECK(r.Update(f, 0, 0, out) == Action::None);

    // A pistol shot: starts at once, runs at least kMinFrames while the shooter's state still shows aiming
    // (the event came first), then ends once the shooter is out of (1, 5).
    r.Push(s, 1);
    CHECK(r.Update(f, 1, 0, out) == Action::Start && out.weapon == 3 && r.Active());
    for (uint32_t i = 1; i < ShotReplay::kMinFrames; i++)
        CHECK(r.Update(f + i, 1, 0, out) == Action::None);
    CHECK(r.Update(f + ShotReplay::kMinFrames, 1, 5, out) == Action::None); // still firing there
    CHECK(r.Update(f + ShotReplay::kMinFrames + 1, 1, 0, out) == Action::End && !r.Active());
    CHECK(r.Update(f + ShotReplay::kMinFrames + 2, 1, 0, out) == Action::None);

    // An automatic weapon held for 2 s: one event, the replay goes on while the shooter's state is (1, 5).
    f = 2000;
    r.Push(s, 1);
    CHECK(r.Update(f, 1, 5, out) == Action::Start);
    for (uint32_t i = 1; i < 120; i++)
        CHECK(r.Update(f + i, 1, 5, out) == Action::None);
    CHECK(r.Update(f + 120, 0, 0, out) == Action::End);

    // A reload (1, 6) keeps it going too.
    f = 3000;
    r.Push(s, 1);
    CHECK(r.Update(f, 1, 6, out) == Action::Start);
    CHECK(r.Update(f + 40, 1, 6, out) == Action::None);
    CHECK(r.Update(f + 41, 1, 0, out) == Action::End);

    // Seven events at once (a stall): only kMaxQueued are kept, started kGapFrames apart, not in one frame.
    f = 4000;
    r.Push(s, 7);
    CHECK(r.Queued() == ShotReplay::kMaxQueued && r.Dropped() == 5);
    CHECK(r.Update(f, 1, 5, out) == Action::Start);
    for (uint32_t i = 1; i < ShotReplay::kGapFrames; i++)
        CHECK(r.Update(f + i, 1, 5, out) == Action::None);
    CHECK(r.Update(f + ShotReplay::kGapFrames, 1, 5, out) == Action::Start && r.Queued() == 0);
    CHECK(r.Update(f + ShotReplay::kGapFrames + ShotReplay::kMinFrames, 1, 0, out) == Action::End);

    // The unit gone: nothing queued, nothing to end.
    r.Push(s, 1);
    r.Clear();
    CHECK(r.Update(f + 500, 0, 0, out) == Action::None && !r.Active());

    // Frame counters wrap.
    f = 0xFFFFFFF0u;
    r.Push(s, 1);
    CHECK(r.Update(f, 1, 5, out) == Action::Start);
    CHECK(r.Update(f + ShotReplay::kMinFrames, 0, 0, out) == Action::End);
}

void TestFallGuard()
{
    FallGuard g;
    const float q[4] = {0, 0, 0, 1};
    auto feed = [&](uint32_t key, float x, float y, float z) {
        float p[3] = {x, y, z};
        return g.Check(key, p, q, 1, 1, 0, 0);
    };
    // A dog on the floor, running about: never restored.
    for (int i = 0; i < 300; i++)
        CHECK(feed(1, static_cast<float>(i), 0.0f, 0.0f) == FallGuard::Verdict::Ok);
    // A spider on the ceiling (Y 295) drops to the floor (Y 0) and stands: its ground goes down.
    for (int i = 0; i < 10; i++)
        feed(2, 0, 295, 0);
    for (int i = 0; i < 30; i++)
        feed(2, 0, 295.0f - 10.0f * static_cast<float>(i), 0);
    for (int i = 0; i < 10; i++)
        CHECK(feed(2, 0, 0, 0) == FallGuard::Verdict::Ok);
    CHECK(g.Find(2) != nullptr && g.Find(2)->ground == 0.0f);
    // A crow spawned at 785 that never stands still, diving 1400 to a floor at -635: no restore.
    for (int i = 0; i < 100; i++)
        CHECK(feed(3, 0, 785.0f - 14.2f * static_cast<float>(i) + ((i & 1) ? 1.0f : 0.0f), 0) == FallGuard::Verdict::Ok);
    // The dog falls through the floor: restored once it is kFallDepth under, then tracked from home again.
    FallGuard::Verdict v = FallGuard::Verdict::Ok;
    int frames = 0;
    for (float y = 0; y > -40000.0f && v == FallGuard::Verdict::Ok; y -= 60.0f, frames++)
        v = feed(1, 300, y, 0);
    CHECK(v == FallGuard::Verdict::Restore);
    CHECK(frames > 40 && frames < 60);
    CHECK(g.Find(1)->home[0] == 0.0f && g.Find(1)->home[1] == 0.0f && g.Find(1)->restores == 1);
    CHECK(g.Back(*g.Find(1), 0)->pos[1] < -3000.0f && g.Back(*g.Find(1), 1)->pos[1] > g.Back(*g.Find(1), 0)->pos[1]);
    CHECK(feed(1, 0, 0, 0) == FallGuard::Verdict::Ok);
    // A unit that lands on something deep below (a stable Y past kMaxStep) is still out of the world.
    for (int i = 0; i < 20; i++)
        feed(4, 0, 0, 0);
    for (int i = 0; i < 20; i++)
        feed(4, 0, -700, 0);
    CHECK(g.Find(4)->ground == 0.0f);
    CHECK(feed(4, 0, -3100, 0) == FallGuard::Verdict::Restore);
    g.Forget(4);
    CHECK(g.Find(4) == nullptr && g.Size() == 3);
}

// The forced target by character (enemy_target.h): which unit each class forces, and which bits a
// puppet leaves out while that unit is missing (the guest's Billy during a record's room init).
void TestForcedTarget()
{
    constexpr uint32_t rebecca = 1, billy = 5; // char ids (0x522AF0): 1..3 Rebecca, 5 and 7 Billy
    TargetRule zombie, crawler, cerberus, crow, marcus, leech, rule;
    CHECK(TargetRuleOf(0x10, zombie) && zombie.word == 2 && zombie.forced == 6 && zombie.rebecca == 2);
    CHECK(TargetRuleOf(0x51, rule) && rule.forced == 6);
    CHECK(TargetRuleOf(0x6B, rule) && rule.forced == 6);
    CHECK(TargetRuleOf(0x2C, crawler) && crawler.word == 2 && crawler.forced == 6 && crawler.rebecca == 2);
    CHECK(TargetRuleOf(0x2A, cerberus) && cerberus.forced == 3 && cerberus.rebecca == 1);
    CHECK(TargetRuleOf(0x2B, crow) && crow.forced == 3);
    CHECK(TargetRuleOf(0x43, marcus) && marcus.forced == 3);
    CHECK(TargetRuleOf(0x40, leech) && leech.word == 1 && leech.forced == 0xC && leech.rebecca == 4);
    CHECK(!TargetRuleOf(0x2F, rule)); // Hunter: checks its target for NULL
    CHECK(!TargetRuleOf(0x39, rule)); // Eliminator
    CHECK(!TargetRuleOf(0x47, rule)); // Queen Leech
    CHECK(!TargetRuleOf(0x1B, rule) && !TargetRuleOf(0x6C, rule));

    // 0x421B20: & 2 -> Rebecca's unit, & 4 -> Billy's, picked by the controlled unit's character.
    CHECK(ForcedTargetOf(zombie, 0x00000001, rebecca) == ForcedTarget::None);
    CHECK(ForcedTargetOf(zombie, 0x2, rebecca) == ForcedTarget::Controlled);
    CHECK(ForcedTargetOf(zombie, 0x2, billy) == ForcedTarget::Partner);
    CHECK(ForcedTargetOf(zombie, 0x4, rebecca) == ForcedTarget::Partner);
    CHECK(ForcedTargetOf(zombie, 0x4, billy) == ForcedTarget::Controlled);
    CHECK(ForcedTargetOf(zombie, 0x6, billy) == ForcedTarget::Partner); // & 2 wins: Rebecca
    CHECK(ForcedTargetOf(zombie, 0x4, 7) == ForcedTarget::Controlled);
    CHECK(ForcedTargetOf(cerberus, 0x1, billy) == ForcedTarget::Partner);
    CHECK(ForcedTargetOf(cerberus, 0x2, billy) == ForcedTarget::Controlled);
    CHECK(ForcedTargetOf(leech, 0x8, rebecca) == ForcedTarget::Partner);
    CHECK(ForcedTargetOf(leech, 0x4, rebecca) == ForcedTarget::Controlled);

    // The crash: the guest's record room init, controlled Rebecca, no Billy yet; the owner's zombie
    // grabs Billy (attrC 0x4 plus other bits). The forced bits are left out, the rest kept.
    CHECK(ForcedBitsToDrop(zombie, 0x10004, rebecca, true, false) == 0x4);
    CHECK(ForcedBitsToDrop(zombie, 0x10004, rebecca, true, true) == 0);
    // A grab on Rebecca while Rebecca is controlled: nothing to leave out, partner or not.
    CHECK(ForcedBitsToDrop(zombie, 0x2, rebecca, true, false) == 0);
    // After the swap: Billy controlled, Rebecca (the puppet) not there yet.
    CHECK(ForcedBitsToDrop(zombie, 0x2, billy, true, false) == 0x2);
    CHECK(ForcedBitsToDrop(zombie, 0x6, billy, true, false) == 0x6);
    CHECK(ForcedBitsToDrop(zombie, 0x4, billy, true, false) == 0);
    // No forced target: nothing, whatever is missing.
    CHECK(ForcedBitsToDrop(zombie, 0x18001, billy, false, false) == 0);
    // No controlled unit: nothing can be targeted.
    CHECK(ForcedBitsToDrop(zombie, 0x4, 0, false, true) == 0x4);
    CHECK(ForcedBitsToDrop(crawler, 0x4, rebecca, true, false) == 0x4);
    CHECK(ForcedBitsToDrop(marcus, 0x2, rebecca, true, false) == 0x2);
    CHECK(ForcedBitsToDrop(leech, 0x8, rebecca, true, false) == 0x8);
    CHECK(ForcedBitsToDrop(leech, 0x8, billy, true, false) == 0);
}

// Marcus's 0x41 leech children: parked (act flag 0xFFFF) and hidden (hide reason 0x2) travel in the state's variant.
void TestLeechVariant()
{
    CHECK(LeechVariant(0xFFFF, 0) == kLeechParked);
    CHECK(LeechVariant(0, 0x2) == kLeechHidden);
    CHECK(LeechVariant(0xFFFF, 0x6) == (kLeechParked | kLeechHidden));
    CHECK(LeechVariant(0, 0x4) == 0); // another hide reason (a scene change) isn't Marcus's
    CHECK(LeechVariant(1, 0) == 0);   // only 0xFFFF is parked
    CHECK(LeechActFlg(LeechVariant(0xFFFF, 0)) == 0xFFFF);
    CHECK(LeechActFlg(LeechVariant(0, 0x2)) == 0);
    CHECK(LeechHidden(LeechVariant(0, 0x2)) && !LeechHidden(LeechVariant(0xFFFF, 0)));
    // It survives the wire.
    EnemyRoomBatch b;
    b.room = 41;
    EnemyState s = MakeState(41, 124, 0x41);
    s.id = EnemyNetId::Child(41, 124, 0x41, 3);
    s.variant = LeechVariant(0xFFFF, 0x2);
    b.states = {s};
    EnemyRoomBatch back = RoundTrip(b);
    CHECK(back.states.size() == 1 && back.states[0] == s && back.states[0].id.childIndex == 3);
    CHECK(LeechActFlg(back.states[0].variant) == 0xFFFF && LeechHidden(back.states[0].variant));
}

int main()
{
    for (int who = 0; who < 4; who++)
        TestEnemyRestart(who);
    TestDyingPuppet();
    TestFirstDeathCopy();
    TestDelayedLatest();
    TestFormat();
    TestBossState();
    TestSpectatorHandsOver();
    TestReloadKeepsLiveStates();
    TestRejoinTakesHostUnits();
    TestBatchSplit();
    TestRouting();
    TestTakeoverAction();
    TestInterpolation();
    TestSharedRoom(0.0, 0, 1, "clean");
    TestSharedRoom(0.2, 30, 2, "lossy");
    TestSpawnMismatch();
    TestHandoffHostLeaves(0.0, 4);
    TestHandoffHostLeaves(0.2, 5);
    TestHandoffHostEnters(0.0, 6);
    TestHandoffHostEnters(0.2, 7);
    TestHandoffTimeoutAndDisconnect();
    TestNoBatchBeforeTakeoverWritten();
    TestBoundedMaps();
    TestLateDeath();
    TestDedupe();
    TestMalformed();
    TestLeechPieces();
    TestEventFrames();
    TestForcedTarget();
    TestPuppetRotation();
    TestAttackerOnThisPc();
    TestCrawlerHitBy();
    TestHoldAiWithoutPlayer();
    TestRetargetFromDeparted();
    TestFallGuard();
    TestShotReplay();
    TestLeechVariant();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("coop_enemy_test: all tests passed\n");
    return 0;
}
