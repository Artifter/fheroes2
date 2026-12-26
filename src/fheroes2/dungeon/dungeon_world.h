/***************************************************************************
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "rand.h"

// The Dungeon is a separate game: a fast turn-based roguelike. The player is a single creature. Every key press is a turn and everyone else moves after it.
//
// This file contains the rules only. It must not depend on rendering, sounds, input or any rules of the original game, so it is possible to run thousands of
// games without a window. Everything that happens during a turn is reported as a list of events for the view.
namespace Dungeon
{
    struct Pos
    {
        int32_t x{ 0 };
        int32_t y{ 0 };

        bool operator==( const Pos & other ) const
        {
            return x == other.x && y == other.y;
        }

        bool operator!=( const Pos & other ) const
        {
            return !( *this == other );
        }

        Pos operator+( const Pos & other ) const
        {
            return { x + other.x, y + other.y };
        }

        Pos operator-( const Pos & other ) const
        {
            return { x - other.x, y - other.y };
        }

        Pos operator*( const int32_t value ) const
        {
            return { x * value, y * value };
        }
    };

    inline constexpr std::array<Pos, 4> directions4{ { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } } };
    inline constexpr std::array<Pos, 8> directions8{ { { 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 } } };

    // Number of steps without diagonal movement.
    int32_t getDistance( const Pos & from, const Pos & to );
    // The biggest of horizontal and vertical distances.
    int32_t getRange( const Pos & from, const Pos & to );
    // The main direction from one position to another: one of directions4.
    Pos getDirection( const Pos & from, const Pos & to );

    // ---------------------------------------------------------------- Floor

    enum class TileType : uint8_t
    {
        // Solid rock, never visible.
        NOTHING,
        FLOOR,
        WALL,
        // A wall which breaks when an explosion hits it or somebody is thrown into it. There is usually something behind it.
        CRACKED_WALL,
        // An open doorway. It is a floor for everyone.
        DOORWAY,
        // Bars that are closed until all enemies in the room are dead.
        CLOSED_BARS,
        // Opens with a key.
        LOCKED_DOOR,
        STAIRS,
        // Kills enemies that are pushed into it. Walking creatures avoid it, the hero falls to the next floor and gets hurt. Flying creatures ignore it.
        CHASM,
        // Hurts everyone who ends a move on it while the spikes are up, see World::areSpikesUp(). If 'variant' is 0 they are always up. Variants 1 and 2 go up and
        // down every turn and are opposite to each other.
        SPIKES,
        // Puts out fire, conducts lightning.
        WATER,
        // Turns into a chasm when somebody leaves it. 'variant' is 1 if somebody stands on it.
        CRUMBLING,
        // Something stands on the floor and nobody can walk through it, see Fixture.
        OBJECT
    };

    enum class WallTorch : uint8_t
    {
        NONE,
        BURNING,
        // The hero took the fire to refill his own torch.
        BURNT_OUT
    };

    inline constexpr uint8_t eternalFire{ 255 };

    struct Cell
    {
        TileType type{ TileType::NOTHING };
        // For different images of the same tile and for the period of spikes.
        uint8_t variant{ 0 };
        WallTorch torch{ WallTorch::NONE };

        bool isExplored{ false };
        bool isVisible{ false };

        // Turns left. Fire that lasts for 'eternalFire' turns never burns out.
        uint8_t fire{ 0 };
        uint8_t poison{ 0 };
        uint8_t ice{ 0 };

        // Index in Floor::rooms or -1 for corridors and walls.
        int16_t room{ -1 };
    };

    enum class RoomType : uint8_t
    {
        START,
        NORMAL,
        // The doors close when the hero enters. They open when everybody is dead and a reward appears.
        ARENA,
        // Several artifacts on pedestals, only one can be taken.
        TREASURE,
        SHOP,
        // Behind a locked door.
        VAULT,
        // Offers power for a part of the maximum health.
        ALTAR,
        SECRET,
        STAIRS,
        BOSS,

        // Special rooms, see dungeon_map_rooms.h. Every one of them appears not more than once per run.
        GAMBLING,
        CURSE,
        PRISON,
        DUEL,
        CRUMBLING,
        LIBRARY,
        FORGE,

        // Take one of the artifacts and something happens.
        // The artifacts are behind blades which go up and down.
        BLADES,
        // The floor falls down behind the hero.
        COLLAPSE,
        // Lines of fire cross the closed room.
        FLAMES,
        // Enemies come from everywhere until the time is over.
        SIEGE
    };

    struct Room
    {
        RoomType type{ RoomType::NORMAL };
        int32_t x{ 0 };
        int32_t y{ 0 };
        int32_t width{ 0 };
        int32_t height{ 0 };

        // Doorways of the room which can be closed by bars.
        std::vector<Pos> doors;

        bool isEntered{ false };
        // True when the room does not need to be fought for anymore.
        bool isCleared{ false };
        // The number of groups of enemies which are going to appear in this room after the current one is dead.
        int32_t wavesLeft{ 0 };
        // The trial of the room: turns until its end, its length and a random number for its details.
        int32_t trialTurns{ 0 };
        int32_t trialLength{ 0 };
        int32_t trialSeed{ 0 };

        bool contains( const Pos & pos ) const
        {
            return pos.x >= x && pos.y >= y && pos.x < x + width && pos.y < y + height;
        }
    };

    enum class PickupType : uint8_t
    {
        GOLD,
        // Restores health at once.
        HEART,
        // Refills the torch.
        OIL,
        KEY,
        CHEST,
        ARTIFACT,
        // Potions and bombs, see Consumable. The kind is in 'value'.
        CONSUMABLE
    };

    struct Pickup
    {
        PickupType type{ PickupType::GOLD };
        Pos pos;
        // Amount of gold, health, oil or the kind of a consumable. For chests 1 means that there is an artifact inside, 2 is the same but the chest is cursed.
        int32_t value{ 0 };
        // ID of an item, see dungeon_items.h.
        int32_t itemId{ 0 };
        // The hero needs to pay for it. 0 means it is free.
        int32_t goldPrice{ 0 };
        int32_t healthPrice{ 0 };
        // All other pickups with the same group disappear when one of them is taken. 0 means no group.
        int32_t group{ 0 };
        // Disappears when the time of the gold rush is over.
        bool isMelting{ false };
    };

    enum class FixtureType : uint8_t
    {
        // Eats gold and sometimes gives something back. 'value' is the number of games.
        IDOL,
        // A prisoner is inside, 'value' is the kind of the creature. It needs a key and fights for the hero then.
        CAGE,
        // It is a champion which comes to life when somebody takes the artifact, 'value' is the kind of the creature.
        STATUE,
        // 'value' is Scroll. Only one of them can be read.
        SCROLL,
        // Turns two common artifacts into a rare one.
        FORGE,
        // Explodes soon after the hero walks into it or after an explosion near it.
        POWDER_KEG
    };

    enum class Scroll : uint8_t
    {
        SIGHT,
        SHIELD,
        BLOOD,

        COUNT
    };

    // The hero uses it by walking into it.
    struct Fixture
    {
        FixtureType type{ FixtureType::POWDER_KEG };
        Pos pos;
        int32_t value{ 0 };
        // The hero has to walk into some things twice.
        bool isAsked{ false };
    };

    enum class Theme : uint8_t
    {
        CRYPT,
        WARRENS,
        FURNACE
    };

    // Something unusual happens to one floor of every run.
    enum class FloorEvent : uint8_t
    {
        NONE,
        // The torch gives almost no light, but treasures are better. Enemies do not see far as well.
        DARKNESS,
        // Water is everywhere and waves carry away everybody who stands in it.
        FLOOD,
        // A half of the enemies are from another part of the dungeon.
        INVASION,
        // A lot of gold which is going to disappear soon.
        GOLD_RUSH,

        COUNT
    };

    struct Floor
    {
        int32_t width{ 0 };
        int32_t height{ 0 };
        Theme theme{ Theme::CRYPT };
        // Where new enemies come from. It is different from the theme of the floor only during an invasion.
        Theme enemyTheme{ Theme::CRYPT };
        FloorEvent event{ FloorEvent::NONE };
        // Turns until the next wave or until the end of the gold rush.
        int32_t eventTurns{ 0 };
        Pos waveDirection;
        std::vector<Cell> cells;
        std::vector<Room> rooms;
        std::vector<Pickup> pickups;
        // They always stand on tiles of the type OBJECT.
        std::vector<Fixture> fixtures;
        Pos start;
        Pos stairs;

        bool isInside( const Pos & pos ) const
        {
            return pos.x >= 0 && pos.y >= 0 && pos.x < width && pos.y < height;
        }

        // Always returns a valid cell: everything outside of the floor is solid rock.
        const Cell & at( const Pos & pos ) const;
        Cell & at( const Pos & pos );
    };

    // ---------------------------------------------------------------- Creatures

    enum class Status : uint8_t
    {
        // Skips turns.
        STUN,
        // Skips turns. The next hit deals double damage and breaks the ice.
        FROZEN,
        // 1 damage every turn.
        BURNING,
        // 1 damage every second turn. Stacks add up.
        POISON,
        // Runs away from the hero.
        FEAR,
        // Fights for the hero.
        CHARM,
        // Takes 1 more damage from everything.
        MARK,

        COUNT
    };

    // What an enemy is going to do in its next turn. It is always visible to the player, this makes the game fair.
    enum class IntentType : uint8_t
    {
        NONE,
        // Waits or sleeps.
        IDLE,
        MOVE,
        // Everyone on 'tiles' will be hit.
        ATTACK,
        // Something else: summoning, healing and so on.
        SPECIAL,
        // Only in the real time. It aims and is going to shoot, the first of 'tiles' shows where. These tiles are not dangerous: the shot itself is, see Shot.
        AIM
    };

    struct Intent
    {
        IntentType type{ IntentType::NONE };
        std::vector<Pos> tiles;
        int32_t damage{ 0 };
    };

    // What makes an elite enemy special.
    enum class Trait : uint8_t
    {
        NONE,
        // Leaves a bomb when it dies.
        EXPLOSIVE,
        // Two smaller ones appear when it dies.
        SPLITTING,
        // Gives shields to its friends.
        GUARDIAN,
        // Leaves fire behind.
        FIERY,
        // Does not rest and makes two steps at once.
        SWIFT,
        // Teleports after every wound.
        BLINKING
    };

    struct Actor
    {
        // Unique for the whole run. The hero always has 'heroId'.
        int32_t id{ 0 };
        // Monster::MonsterType, only for the image.
        int32_t monsterId{ 0 };
        // Index of the kind of an enemy, see dungeon_enemies.h.
        int32_t kind{ -1 };

        Pos pos;
        // One of directions4.
        Pos facing{ 1, 0 };

        int32_t hp{ 1 };
        int32_t maxHp{ 1 };
        int32_t damage{ 1 };

        std::array<int16_t, static_cast<size_t>( Status::COUNT )> statuses{};

        bool isAwake{ false };
        bool isFlying{ false };
        // Goes through walls.
        bool isGhost{ false };
        bool isElite{ false };
        bool isBoss{ false };
        // Cannot be pushed.
        bool isHeavy{ false };
        // Fire does nothing to it.
        bool isFireproof{ false };
        // Fights for the hero permanently.
        bool isAlly{ false };

        Trait trait{ Trait::NONE };
        // It is as strong as the real time needs, see hardenEnemy().
        bool isHardened{ false };
        // The player has already seen the name of the trait.
        bool isIntroduced{ false };
        // The number of blows which will be stopped by a shield.
        int32_t guard{ 0 };

        Intent intent;

        // Only for the real time, in ticks of the clock: the time until its next action, the whole length of this pause and the length of its last step.
        int32_t delay{ 0 };
        int32_t delayLength{ 0 };
        int32_t stepLength{ 0 };

        // Free to use by the artificial intelligence of an enemy.
        int32_t timer{ 0 };
        int32_t phase{ 0 };
        Pos memory;

        bool isAlive() const
        {
            return hp > 0;
        }

        bool has( const Status status ) const
        {
            return statuses[static_cast<size_t>( status )] > 0;
        }

        int16_t & operator[]( const Status status )
        {
            return statuses[static_cast<size_t>( status )];
        }
    };

    inline constexpr int32_t heroId{ 1 };

    // ---------------------------------------------------------------- Damage and attacks

    enum class Element : uint8_t
    {
        PHYSICAL,
        FIRE,
        ICE,
        LIGHTNING,
        POISON,
        HOLY
    };

    struct Damage
    {
        // Already doubled for critical hits.
        int32_t amount{ 1 };
        Element element{ Element::PHYSICAL };
        // ID of the creature that is responsible for it or 0 for traps, fire and so on.
        int32_t sourceId{ 0 };
        // The direction of the blow, needed for pushing and for the animation.
        Pos direction{ 0, 0 };
        bool isCritical{ false };
        // Damage caused by an effect which was caused by another effect... Effects are not triggered when this value reaches 'maxChainDepth'.
        int32_t depth{ 0 };
    };

    inline constexpr int32_t maxChainDepth{ 4 };

    // The attack of the hero. Items change it before it happens, so all their effects add up.
    struct Attack
    {
        Pos direction;
        int32_t damage{ 1 };
        Element element{ Element::PHYSICAL };
        // Critical hits deal double damage. In percents.
        int32_t criticalChance{ 0 };
        // How many tiles in a line are hit.
        int32_t reach{ 1 };
        // The hero shoots at the first enemy on the line within this distance. 0 means no shooting.
        int32_t shootingRange{ 0 };
        // Additional projectiles: 2 more diagonal ones, 1 more backwards and so on.
        std::vector<Pos> extraDirections;
        // The projectile goes through this number of enemies.
        int32_t pierce{ 0 };
        // The projectile or the blow jumps to another close enemy.
        int32_t bounces{ 0 };
        // Enemies to the left and to the right of the target are also hit.
        bool isSweeping{ false };
        // All 8 tiles around are hit.
        bool isWhirlwind{ false };
        // The enemy flies this number of tiles. Hitting a wall or another creature hurts both.
        int32_t push{ 0 };
        // Applied to everyone who was hit: status and duration.
        std::vector<std::pair<Status, int32_t>> statuses;
        // The attack is repeated.
        int32_t repeats{ 0 };
        // Radius of the explosion at the place of the hit. 0 means no explosion.
        int32_t explosionRadius{ 0 };
        // Set for repeated attacks to avoid endless loops.
        int32_t depth{ 0 };
    };

    // ---------------------------------------------------------------- Hero

    enum class HeroType : uint8_t
    {
        PIKEMAN,
        WOLF,
        ELF,
        VAMPIRE,
        ROGUE,
        MAGE,

        COUNT
    };

    enum class Consumable : uint8_t
    {
        // Restores health.
        MERCURY,
        // A bomb: explodes in 2 turns.
        SULFUR,
        // Freezes all visible enemies.
        CRYSTAL,

        COUNT
    };

    struct OwnedItem
    {
        int32_t itemId{ 0 };
        // Free to use by the item, for example for counting hits.
        int32_t counter{ 0 };
        // Also free to use: a place on the floor.
        Pos pos;
    };

    // Everything that items can change permanently. It is calculated from scratch by World::updateStats() whenever the hero gets an item.
    struct HeroStats
    {
        int32_t damage{ 1 };
        int32_t maxHp{ 10 };
        int32_t criticalChance{ 5 };
        // Reduces every damage by this amount, but at least 1 damage is always dealt.
        int32_t armor{ 0 };
        int32_t reach{ 1 };
        int32_t shootingRange{ 0 };
        // In percents.
        int32_t dodgeChance{ 0 };
        // The biggest radius of light.
        int32_t lightRadius{ 7 };
        // How many turns 1 unit of oil burns. The torch has 'maxTorch' units.
        int32_t torchTurns{ 3 };
        // In percents.
        int32_t goldBonus{ 0 };
        // Enemies do not move after every Nth step of the hero. 0 means never.
        int32_t freeStepPeriod{ 0 };
        // In percents.
        int32_t attackSpeed{ 100 };
        int32_t walkSpeed{ 100 };
        // How much slower the clock of enemies is, in percents. It works only if they have their own clock.
        int32_t enemySlowness{ 0 };
        // In turns.
        int32_t abilityCooldown{ 10 };
        int32_t shopDiscount{ 0 };
        // In percents, affects chests and rewards.
        int32_t luck{ 0 };
        bool isFlying{ false };
        bool isFireproof{ false };
        // Monster::MonsterType if the hero was turned into another creature, only for the image.
        int32_t monsterId{ 0 };
    };

    inline constexpr int32_t maxTorch{ 100 };

    struct Bomb
    {
        Pos pos;
        int32_t turns{ 2 };
        int32_t radius{ 1 };
        int32_t damage{ 4 };
        bool isKeg{ false };
        // The previous place of a bomb that moves, otherwise it is outside of the floor.
        Pos from{ -1, -1 };
    };

    // Shots do not care about tiles, they fly everywhere. One tile is so many units of length.
    inline constexpr int32_t shotTileSize{ 480 };

    enum class Projectile : uint8_t
    {
        ARROW,
        MAGIC,
        FIREBALL,
        ICE,
        BONE,
        ROCK,
        LIGHTNING
    };

    // Something that flies across the room in the real time and hurts the first foe on its way. Friends of the shooter let it pass.
    struct Shot
    {
        // Unique for the whole run. The world sets it.
        int32_t id{ 0 };
        Projectile kind{ Projectile::ARROW };
        Element element{ Element::PHYSICAL };
        int32_t sourceId{ 0 };
        // It belongs to a friend of the hero.
        bool isFriendly{ false };

        // The middle of the first tile of the floor is { shotTileSize / 2, shotTileSize / 2 }.
        Pos place;
        // For every tick of the clock.
        Pos speed;
        int32_t damage{ 1 };
        // Ticks until it falls.
        int32_t life{ 60 };
        // Half of its size. The hero himself has a size too.
        int32_t radius{ 60 };

        Status status{ Status::COUNT };
        int32_t statusTurns{ 0 };
        // The number of tiles. A negative value pulls the target to the place where the shot comes from.
        int32_t push{ 0 };
        // It breaks into this number of small pieces when it hits a wall.
        int32_t splinters{ 0 };
    };

    struct RunStats
    {
        int32_t turns{ 0 };
        int32_t kills{ 0 };
        int32_t goldCollected{ 0 };
        int32_t damageDealt{ 0 };
        int32_t damageTaken{ 0 };
        int32_t bestCombo{ 0 };
        // Name of the one who killed the hero.
        std::string killer;
    };

    // ---------------------------------------------------------------- Events

    enum class EventType : uint8_t
    {
        // actorId moved 'from' -> 'to'. value: 0 - walking, 1 - dash or jump, 2 - pushed, 3 - teleported.
        MOVE,
        // actorId struck in the direction of 'to'.
        ATTACK,
        // Something flew 'from' -> 'to'. value: see Projectile.
        PROJECTILE,
        // actorId at 'to' lost 'value' health. element is set. flag: critical.
        HIT,
        // actorId avoided damage at 'to'.
        DODGE,
        // actorId with 'monsterId' died at 'to'.
        DEATH,
        // actorId got 'value' health at 'to'.
        HEAL,
        // Explosion at 'to', 'tiles' are affected. element is set.
        EXPLOSION,
        // Lightning through 'tiles' one after another.
        LIGHTNING,
        // actorId got a status: value is Status.
        STATUS,
        // New actorId appeared at 'to'.
        SPAWN,
        // The hero got a pickup at 'to'. value: PickupType, itemId is set for artifacts.
        PICKUP,
        // The power of itemId worked at 'to'. The view highlights the item.
        ITEM_POWER,
        // Doors were closed or opened ('flag' is true if they were closed) at 'tiles'.
        DOORS,
        WALL_BROKEN,
        // A short text flies up from 'to'.
        FLOATING_TEXT,
        // A line in the log.
        MESSAGE,
        // value: number of kills in a row.
        COMBO,
        // The hero used his ability.
        ABILITY,
        ROOM_CLEARED,
        // The torch went out or was lit again (flag is true if it is burning).
        TORCH,
        BOSS_APPEARED,
        // Something important: a big line and a small one, they are separated by a line break. It is red if 'flag' is true.
        BANNER,
        SHAKE,
        NEW_FLOOR,
        HERO_DIED,
        VICTORY
    };

    struct Event
    {
        EventType type{ EventType::MESSAGE };
        // Events with the same step happen simultaneously. The hero acts at step 0, consequences have bigger numbers and the enemies act after them.
        int32_t step{ 0 };
        int32_t actorId{ 0 };
        int32_t monsterId{ 0 };
        Pos from;
        Pos to;
        int32_t value{ 0 };
        int32_t itemId{ 0 };
        Element element{ Element::PHYSICAL };
        bool flag{ false };
        std::vector<Pos> tiles;
        std::string text;
    };

    // ---------------------------------------------------------------- World

    enum class ActionType : uint8_t
    {
        // Moves, attacks or opens something in the given direction.
        MOVE,
        WAIT,
        // The unique ability of the hero (Space).
        ABILITY,
        // Uses the consumable with the index 'value'.
        USE,
        // One tick of the clock of the world, the hero does nothing. Every enemy has its own pace, shots fly. The last tick ends the turn. 'direction' tells where
        // inside of his tile the hero stands: {0, 0} is the middle third of it, {-1, 0} is the left one and so on.
        CLOCK,
        // A blow or a shot that has reached the enemy at 'offset' from the hero. The hero and enemies are not always in the middle of their tiles, so the player hits
        // the one who is visible there.
        STRIKE,
        // A quick jump over 2 tiles, only in the real time. Nothing hurts the hero at this moment and nobody can stop him.
        DASH,

        COUNT
    };

    // The number of ticks in every turn.
    inline constexpr int32_t clockGroupCount{ 6 };

    // The value of the action MOVE. The hero attacks only somebody who stands in his way. Without it he attacks everybody who can be reached in this direction.
    inline constexpr int32_t onlyWalk{ 1 };

    struct Action
    {
        ActionType type{ ActionType::WAIT };
        Pos direction;
        int32_t value{ 0 };
        // The action is not a turn: enemies do not answer to it because they have their own clock, see ActionType::CLOCK.
        bool isFree{ false };
        // Only for ActionType::STRIKE.
        Pos offset{};
    };

    enum class RunState : uint8_t
    {
        PLAYING,
        DEAD,
        VICTORY
    };

    class World
    {
    public:
        // Locked artifacts never appear.
        World( const HeroType heroType, const uint32_t seed, std::vector<int32_t> lockedItems = {} );

        World( const World & ) = delete;
        World & operator=( const World & ) = delete;

        // Makes a turn. Returns false if the action is impossible: no time passes in this case.
        bool act( const Action & action );

        // Returns all events since the last call.
        std::vector<Event> takeEvents()
        {
            return std::exchange( _events, {} );
        }

        // ------------------------ State. The view only reads it, items and enemies can change it.

        Floor floor;
        // Floors are counted from 1.
        int32_t depth{ 1 };
        RunState state{ RunState::PLAYING };

        Actor hero;
        HeroType heroType{ HeroType::PIKEMAN };
        HeroStats stats;
        std::vector<OwnedItem> items;
        std::array<int32_t, static_cast<size_t>( Consumable::COUNT )> consumables{};
        int32_t gold{ 0 };
        int32_t keys{ 0 };
        // 0 .. maxTorch.
        int32_t torch{ maxTorch };
        // Turns until the ability can be used again.
        int32_t abilityCooldown{ 0 };
        // Damage which will be absorbed before the health.
        int32_t shield{ 0 };
        // Maximum health that was paid for power.
        int32_t sacrificedHealth{ 0 };
        // Damage that does not come from artifacts.
        int32_t bonusDamage{ 0 };
        // Rooms which were already in this run: one bit for every RoomType.
        uint32_t usedRooms{ 0 };
        // The floor where something unusual happens.
        int32_t eventDepth{ 0 };

        // Kills in a row and the number of turns until this row ends. Combos give more gold, and from 5 kills more damage as well.
        int32_t combo{ 0 };
        // What the last attack was made of, only for pictures.
        Element attackElement{ Element::PHYSICAL };
        int32_t comboTurns{ 0 };

        std::vector<Actor> enemies;
        std::vector<Bomb> bombs;
        std::vector<Shot> shots;

        // Everything below is only for the real time.
        // Enemies have their own clock.
        bool isRealTime{ false };
        // Ticks while nobody can hurt the hero: after a wound and during a dash.
        int32_t safeTicks{ 0 };
        // Ticks until the next dash.
        int32_t dashCooldown{ 0 };

        RunStats run;

        // IDs of artifacts that the player has not unlocked yet.
        const std::vector<int32_t> lockedItems;

        // ------------------------ Information

        // The length of a turn in the real time. Enemies think faster on every next floor.
        double getTurnDuration() const
        {
            return _getUsualTurnDuration() * 100 / std::max( 100 - stats.enemySlowness, 25 );
        }
        // Converts milliseconds into ticks of the clock. The result is never shorter and never 0.
        int32_t getTicks( const int32_t milliseconds ) const;
        // The length of the pause between two dashes in ticks.
        int32_t getDashPeriod() const
        {
            return getTicks( 1300 );
        }
        // The place of the hero in units of shots and how it changes during a tick.
        Pos getHeroPlace() const;
        Pos getHeroSpeed() const;

        // The current radius of the hero's light. It depends on the torch.
        int32_t getLightRadius() const;

        // Do the spikes hurt at this moment?
        bool areSpikesUp( const Pos & pos ) const;
        // The final price in gold with all discounts.
        int32_t getPrice( const Pickup & pickup ) const;
        // Is this creature an enemy of the hero at this moment? Returns false for the hero, allies and charmed creatures.
        static bool isHostile( const Actor & actor );

        // Returns nullptr if nobody alive is there. The hero is also a creature.
        Actor * getActorAt( const Pos & pos );
        Actor * getActorById( const int32_t id );

        // Is the tile suitable for the given creature, ignoring other creatures.
        bool isPassable( const Pos & pos, const Actor & actor ) const;
        // The same but also there must be nobody.
        bool isFree( const Pos & pos, const Actor & actor );
        // Blocks sight and projectiles.
        bool isOpaque( const Pos & pos ) const;
        bool hasLineOfSight( const Pos & from, const Pos & to ) const;

        // Enemies that are alive, awake or not, and visible to the hero. Allies are not included.
        std::vector<Actor *> getVisibleEnemies();
        std::vector<Actor *> getEnemiesAround( const Pos & center, const int32_t range );
        // Returns nullptr if there is nobody within the range.
        Actor * getNearestEnemy( const Pos & center, const int32_t range, const int32_t exceptId = 0 );

        // The next step on the shortest way or {0, 0} if there is no way. Other creatures are obstacles.
        Pos getStepTowards( const Actor & actor, const Pos & target );
        Pos getStepAway( const Actor & actor, const Pos & target );

        // ------------------------ Actions for items and enemies. All of them produce events.

        // Returns the damage that was really dealt. IMPORTANT: the target can die but it is not removed from 'enemies' until the end of the turn.
        int32_t hurt( Actor & target, Damage damage );
        void heal( Actor & target, const int32_t amount );
        void addStatus( Actor & target, const Status status, const int32_t turns );

        // Hits everyone except for the hero in the area unless 'isHeroHurt' is true. Breaks cracked walls.
        void explode( const Pos & center, const int32_t radius, const Damage & damage, const bool isHeroHurt );
        // Jumps between the closest enemies.
        void chainLightning( const Pos & from, const int32_t jumps, const Damage & damage );
        void push( Actor & target, const Pos & direction, const int32_t distance, const int32_t depthOfChain );
        // Returns the first creature on the way. The hero's projectiles ignore allies.
        Actor * findTarget( const Pos & from, const Pos & direction, const int32_t range, const bool isHeroShooting );

        // The direction can have any length. 'speed' is in units per tick, see Shot.
        void addShot( Shot shot, const Pos & direction, const int32_t speed );

        void addFire( const Pos & pos, const int32_t turns );
        void addPoison( const Pos & pos, const int32_t turns );

        // The step is made if the tile is free.
        bool moveActor( Actor & actor, const Pos & to, const int32_t moveKind = 0 );
        void teleport( Actor & actor, const Pos & to );

        // Returns nullptr if there is no place around. IMPORTANT: this call can invalidate references to enemies, except for calls from Enemy::act: new enemies
        // are added at the end of the turn. The usual health is used if 'health' is 0.
        void spawnEnemy( const int32_t kind, const Pos & pos, const bool isAlly = false, const int32_t health = 0 );
        // The same but for a prepared creature, which appears exactly at its position.
        void addEnemy( Actor actor );
        // Opens or closes all doors of the room with bars.
        void setDoors( const Room & room, const bool areClosed );
        void addPickup( Pickup pickup );
        void addGold( const int32_t amount, const Pos & pos );
        void addItem( const int32_t itemId );
        void addTorch( const int32_t amount );

        // Performs the attack of the hero with all effects of the items.
        void attack( Attack attack );
        // Creates the basic attack of the hero in the given direction and lets all items change it.
        Attack makeAttack( const Pos & direction );

        bool hasItem( const int32_t itemId ) const;
        void updateStats();

        void addEvent( Event event );
        void addMessage( std::string text );
        void addFloatingText( const Pos & pos, std::string text );
        void addBanner( const std::string & title, const std::string & text, const bool isRed );
        // Next events will happen after the current ones.
        void nextStep()
        {
            ++_step;
        }

        // Both ends are included.
        int32_t random( const int32_t from, const int32_t to );
        bool chance( const int32_t percent )
        {
            return percent > 0 && random( 1, 100 ) <= percent;
        }

        Rand::PCG32 & generator()
        {
            return _generator;
        }

        // Recalculates which cells the hero sees.
        void updateVision();

        // ------------------------ Only for test runs, see dungeon_dev.h.

        struct Cheats
        {
            // The hero is hurt as usual but he does not lose health.
            bool isImmortal{ false };
            // Everybody who is hurt by the hero dies.
            bool isOneHitKill{ false };
            // All others stand still.
            bool areEnemiesFrozen{ false };
        };

        Cheats cheats;

        // Moves the hero to any floor at once.
        void goToFloor( const int32_t newDepth );
        // Must be called after changes which were made not by act().
        void finishChanges();

    private:
        void _enterFloor( const int32_t newDepth );
        void _registerEnemies( const bool isNewFloor );
        void _breakWall( const Pos & pos );
        bool _performHeroAction( const Action & action );
        bool _moveHero( const Pos & direction, const bool isWalking );
        bool _useConsumable( const int32_t index );
        void _collectPickups();
        void _openChest( const Pos & pos );
        void _finishTurn();
        // Without artifacts which make the time slower: ticks are counted with it, so shots and pauses of enemies become longer because of them as well.
        double _getUsualTurnDuration() const
        {
            return 745.0 - 45.0 * depth;
        }
        void _moveEnemies();
        bool _runClock( const Pos & heroShift );
        void _moveShots();
        // Returns true if the shot has hit somebody or something.
        bool _moveShot( Shot & shot, const Pos & way );
        bool _dashHero( const Pos & direction );
        bool _strikeAt( const Pos & direction, const Pos & target );
        void _finishFreeAction( const bool isStep );
        void _applyItemsOnTurn();
        void _applyStatuses( Actor & actor );
        void _applyTile( Actor & actor );
        void _updateTiles();
        void _updateRooms();
        void _updateBombs();
        void _killActor( Actor & actor, const Damage & damage );
        void _killHero( const Damage & damage );
        void _removeDead();
        void _strike( const Attack & attack, const Pos & direction );
        void _hitTarget( Actor & target, const Attack & attack, const Pos & direction );

        Rand::PCG32 _generator;
        std::vector<Event> _events;
        std::vector<Actor> _newEnemies;
        int32_t _step{ 0 };
        int32_t _lastActorId{ heroId };
        int32_t _lastShotId{ 0 };
        // The number of the next tick in the current turn.
        int32_t _tick{ 0 };
        // The last places of the hero, the newest one is the first.
        std::array<Pos, 4> _heroPlaces{};
        int32_t _heroSteps{ 0 };
        // Steps that were not turns. The torch burns because of them as well.
        int32_t _freeSteps{ 0 };
        // The enemy that was chosen by the player, see ActionType::STRIKE. It is 0 most of the time.
        int32_t _struckId{ 0 };
        // The same spikes hurt the hero only once while they are up.
        int32_t _spikesTurn{ -1 };
        Pos _spikesPos{ -1, -1 };
        // Faster attacks give an additional attack from time to time if there is no clock. In percents.
        int32_t _spareTime{ 0 };
        bool _isStairsReached{ false };
        // The hero needs to press the key twice to jump into a chasm.
        Pos _jumpWarning{ -1, -1 };
        int32_t _fallDamage{ 0 };
    };
}
