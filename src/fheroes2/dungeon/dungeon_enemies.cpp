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

#include "dungeon_enemies.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>

#include "dungeon_map.h"
#include "monster.h"
#include "rand.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // Every enemy has one simple pattern which can be learned. The common rules are:
    // - an enemy does what it has announced, then it announces the next action. So there is always one turn to step away;
    // - an enemy which has missed loses its balance and needs more time to recover: dodging is rewarded;
    // - below the crypt nobody rests after coming close, and most of the enemies of the last floors do not rest after a step at all;
    // - attacks hit everyone on the tiles, other enemies included;
    // - the hero always has a place to go. If there is none then only one weak enemy dares to attack and only every second turn.
    enum EnemyKind : int32_t
    {
        SKELETON,
        ZOMBIE,
        PLAGUE_ZOMBIE,
        GHOST,
        VAMPIRE,
        MUMMY,
        LICH,
        DWARF,
        DRUID,
        // Called by druids.
        BONES,

        GOBLIN,
        ROGUE,
        ORC,
        WOLF,
        BOAR,
        OGRE,
        TROLL,
        UNICORN,
        CENTAUR,
        NOMAD,
        HALFLING,
        ROC,

        SPRITE,
        GARGOYLE,
        FIRE_ELEMENTAL,
        EARTH_ELEMENTAL,
        AIR_ELEMENTAL,
        MINOTAUR,
        MEDUSA,
        GENIE,
        IRON_GOLEM,
        PHOENIX,
        WATER_ELEMENTAL,

        BONE_DRAGON,
        LICH_LORD,
        CYCLOPS,
        HYDRA,
        BLACK_DRAGON,
        TITAN,

        KIND_COUNT
    };

    enum class Role : uint8_t
    {
        // Many of them are not a problem.
        WEAK,
        // Comes from an unusual side: dashes, jumps and so on.
        HUNTER,
        // Attacks from afar.
        SHOOTER,
        // Slow and strong.
        TANK,
        // Changes the rules. No more than one in a group.
        TRICKSTER,
        BOSS
    };

    // The pace of an enemy in the real time, everything is in milliseconds.
    struct Pace
    {
        // One tile.
        int32_t step{ 480 };
        // From the announcement of a blow until the blow.
        int32_t windup{ 600 };
        // Every turn of rest after an attack.
        int32_t rest{ 450 };
    };

    // Nobody can answer faster than this.
    constexpr int32_t shortestWindup{ 520 };

    struct Pattern
    {
        // Does what was announced.
        void ( *perform )( World & world, Actor & self, const Intent & intent ){ nullptr };
        // Announces the next action. The last parameter is what was announced for the current turn.
        void ( *plan )( World & world, Actor & self, const Intent & previous ){ nullptr };
        Role role{ Role::WEAK };
        // The first floor where it can be met.
        int32_t minDepth{ 1 };
        // Special reactions, see EnemyInfo::onHurt and EnemyInfo::onDeath.
        void ( *hurt )( World & world, Actor & self, const Damage & damage ){ nullptr };
        void ( *die )( World & world, const Actor & self ){ nullptr };
        // The same as 'plan' but for the real time. It is needed only if the usual one is not good enough for somebody who never waits.
        void ( *fight )( World & world, Actor & self, const Intent & previous ){ nullptr };
        // Does what was announced as IntentType::AIM.
        void ( *shoot )( World & world, Actor & self ){ nullptr };
        Pace pace{};
    };

    const Pattern & getPattern( const int32_t kind );

    struct Blow
    {
        Element element{ Element::PHYSICAL };
        int32_t push{ 0 };
        Status status{ Status::COUNT };
        int32_t turns{ 0 };
    };

    // ------------------------------------------------------------------------------------------------------------------------------ Basics

    bool contains( const std::vector<Pos> & tiles, const Pos & pos )
    {
        return std::find( tiles.begin(), tiles.end(), pos ) != tiles.end();
    }

    // Fights for the hero, at least for a while.
    bool isFriend( const Actor & actor )
    {
        return !World::isHostile( actor );
    }

    bool isUnable( const Actor & actor )
    {
        return actor.has( Status::STUN ) || actor.has( Status::FROZEN );
    }

    // The one to attack. Nobody can be found only for friends of the hero.
    Actor * findFoe( World & world, const Actor & self )
    {
        const bool isSelfFriend = isFriend( self );

        Actor * best = isSelfFriend ? nullptr : &world.hero;
        // Friends of the hero attract attention when they are much closer than the hero himself.
        int32_t bestDistance = isSelfFriend ? 9 : getDistance( self.pos, world.hero.pos ) - 1;

        for ( Actor & other : world.enemies ) {
            if ( !other.isAlive() || other.id == self.id || isFriend( other ) == isSelfFriend ) {
                continue;
            }

            const int32_t distance = getDistance( self.pos, other.pos );
            if ( distance < bestDistance && world.hasLineOfSight( self.pos, other.pos ) ) {
                best = &other;
                bestDistance = distance;
            }
        }

        return best;
    }

    void announce( Actor & self, const IntentType type, std::vector<Pos> tiles = {}, const int32_t damage = 0 )
    {
        self.intent.type = type;
        self.intent.tiles = std::move( tiles );
        self.intent.damage = damage;
    }

    void announceIdle( Actor & self )
    {
        announce( self, IntentType::IDLE );
    }

    void turnTo( Actor & self, const Pos & target )
    {
        if ( self.pos != target ) {
            self.facing = getDirection( self.pos, target );
        }
    }

    void announceAttack( const World & world, Actor & self, std::vector<Pos> tiles, const Pos & target, const int32_t damage )
    {
        turnTo( self, target );
        // A friend can stand right in the way.
        const IntentType type = tiles.empty() ? IntentType::IDLE : IntentType::ATTACK;
        // The curse makes everything more dangerous.
        announce( self, type, std::move( tiles ), damage + ( damage > 0 && world.hero.has( Status::MARK ) ? 1 : 0 ) );
    }

    void addEffect( World & world, const EventType type, const Actor & self, const Pos & to, const int32_t value = 0, const Element element = Element::PHYSICAL,
                    std::vector<Pos> tiles = {} )
    {
        Event event;
        event.type = type;
        event.actorId = self.id;
        event.monsterId = self.monsterId;
        event.from = self.pos;
        event.to = to;
        event.value = value;
        event.element = element;
        event.tiles = std::move( tiles );
        world.addEvent( std::move( event ) );
    }

    bool isDangerous( const World & world, const Pos & pos, const Actor & actor )
    {
        if ( actor.isFlying ) {
            return false;
        }

        const Cell & cell = world.floor.at( pos );
        return ( cell.fire > 0 && !actor.isFireproof ) || cell.poison > 0 || cell.type == TileType::SPIKES;
    }

    // Somebody else has announced an attack there.
    bool isUnderAttack( const World & world, const Pos & pos, const Actor & self )
    {
        return std::any_of( world.enemies.begin(), world.enemies.end(), [&pos, &self]( const Actor & other ) {
            return other.isAlive() && other.id != self.id && isFriend( other ) == isFriend( self ) && other.intent.type == IntentType::ATTACK && !isUnable( other )
                   && contains( other.intent.tiles, pos );
        } );
    }

    // Two creatures should not run to the same place.
    bool isClaimed( const World & world, const Pos & pos, const Actor & self )
    {
        return std::any_of( world.enemies.begin(), world.enemies.end(), [&pos, &self]( const Actor & other ) {
            return other.isAlive() && other.id != self.id && other.intent.type == IntentType::MOVE && !other.intent.tiles.empty() && other.intent.tiles.back() == pos;
        } );
    }

    // Suitable for the end of a move.
    bool isGoodPlace( World & world, const Pos & pos, const Actor & self )
    {
        return world.isFree( pos, self ) && !world.isOpaque( pos ) && !isDangerous( world, pos, self ) && !isUnderAttack( world, pos, self )
               && !isClaimed( world, pos, self );
    }

    // Tiles on a line until something solid.
    std::vector<Pos> getLine( const World & world, const Pos & from, const Pos & direction, const int32_t length )
    {
        std::vector<Pos> result;

        for ( int32_t i = 1; i <= length; ++i ) {
            const Pos pos = from + direction * i;
            if ( world.isOpaque( pos ) ) {
                break;
            }

            result.push_back( pos );
        }

        return result;
    }

    // Tiles of a square ring. The ring with the radius 1 is everything around.
    std::vector<Pos> getRing( const World & world, const Pos & center, const int32_t radius )
    {
        std::vector<Pos> result;

        for ( int32_t y = center.y - radius; y <= center.y + radius; ++y ) {
            for ( int32_t x = center.x - radius; x <= center.x + radius; ++x ) {
                const Pos pos{ x, y };
                if ( getRange( center, pos ) == radius && !world.isOpaque( pos ) && world.hasLineOfSight( center, pos ) ) {
                    result.push_back( pos );
                }
            }
        }

        return result;
    }

    std::vector<Pos> getSquare( const World & world, const Pos & center )
    {
        std::vector<Pos> result = getRing( world, center, 1 );
        if ( !world.isOpaque( center ) ) {
            result.push_back( center );
        }

        return result;
    }

    // Three tiles in front of the creature.
    std::vector<Pos> getArc( const World & world, const Pos & from, const Pos & direction )
    {
        const Pos front = from + direction;
        const Pos side{ direction.y, direction.x };

        std::vector<Pos> result;
        for ( const Pos & pos : { front, front + side, front - side } ) {
            if ( !world.isOpaque( pos ) ) {
                result.push_back( pos );
            }
        }

        return result;
    }

    // Three tiles wide, the first tile is the mouth.
    std::vector<Pos> getBreath( const World & world, const Pos & from, const Pos & direction, const int32_t length )
    {
        const Pos side{ direction.y, direction.x };
        std::vector<Pos> result = getLine( world, from, direction, length );
        const size_t size = result.size();

        for ( size_t i = 1; i < size; ++i ) {
            for ( const Pos & pos : { result[i] + side, result[i] - side } ) {
                if ( !world.isOpaque( pos ) ) {
                    result.push_back( pos );
                }
            }
        }

        return result;
    }

    // Is it possible to shoot or to run straight from one place to another.
    bool isAligned( World & world, const Pos & from, const Pos & to, const int32_t range, const Actor & self )
    {
        if ( ( from.x != to.x && from.y != to.y ) || from == to || getDistance( from, to ) > range ) {
            return false;
        }

        const Pos direction = getDirection( from, to );
        for ( Pos pos = from + direction; pos != to; pos = pos + direction ) {
            const Actor * other = world.getActorAt( pos );
            if ( world.isOpaque( pos ) || ( other != nullptr && other->id != self.id ) ) {
                return false;
            }
        }

        return true;
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Fairness

    // Checks all attacks which are announced for the next turn. Enemies after 'last' have not announced anything new yet.
    bool isThreatened( const World & world, const Pos & pos, const Actor * last )
    {
        for ( const Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() && World::isHostile( enemy ) && !isUnable( enemy ) && enemy.intent.type == IntentType::ATTACK && contains( enemy.intent.tiles, pos ) ) {
                return true;
            }

            if ( &enemy == last ) {
                break;
            }
        }

        return false;
    }

    bool isSafeForHero( World & world, const Pos & pos )
    {
        const Cell & cell = world.floor.at( pos );
        return world.isFree( pos, world.hero ) && cell.type != TileType::CHASM && cell.fire == 0 && cell.poison == 0
               && ( cell.type != TileType::SPIKES || !world.areSpikesUp( pos ) );
    }

    // Can the hero leave all dangerous tiles in time. 'tiles' are the tiles which nobody has announced yet.
    bool canHeroEscape( World & world, const std::vector<Pos> & tiles, const int32_t steps, const Actor * last )
    {
        const auto isSafe = [&world, &tiles, last]( const Pos & pos ) { return !contains( tiles, pos ) && !isThreatened( world, pos, last ); };

        const Pos start = world.hero.pos;
        if ( isSafe( start ) ) {
            return true;
        }

        if ( isUnable( world.hero ) ) {
            return false;
        }

        const int32_t weaponRange = std::max( { 1, world.stats.reach, world.stats.shootingRange } );
        // In the real time the hero makes at least two steps before any blow, and he can walk and strike at the same time.
        const int32_t stepCount = world.isRealTime ? steps + 1 : steps;

        std::vector<Pos> reached{ start };
        size_t first = 0;

        for ( int32_t i = 0; i < stepCount; ++i ) {
            const size_t levelEnd = reached.size();
            for ( ; first < levelEnd; ++first ) {
                for ( const Pos & direction : directions4 ) {
                    const Pos next = reached[first] + direction;
                    if ( contains( reached, next ) || !isSafeForHero( world, next ) ) {
                        continue;
                    }

                    // Those who have a long weapon attack instead of making a step towards an enemy.
                    if ( first == 0 && !world.isRealTime && world.findTarget( start, direction, weaponRange, true ) != nullptr ) {
                        continue;
                    }

                    if ( isSafe( next ) ) {
                        return true;
                    }

                    reached.push_back( next );
                }
            }
        }

        return false;
    }

    // The last check after every announcement: nobody attacks the hero who has nowhere to go, except for one weak enemy every second turn.
    void keepFair( World & world, const Actor & self )
    {
        if ( canHeroEscape( world, {}, 1, &self ) ) {
            return;
        }

        std::vector<Actor *> attackers;
        bool isBossAttacking = false;

        for ( Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() && World::isHostile( enemy ) && !isUnable( enemy ) && enemy.intent.type == IntentType::ATTACK
                 && contains( enemy.intent.tiles, world.hero.pos ) ) {
                if ( enemy.isBoss ) {
                    // Bosses have their own rules.
                    isBossAttacking = true;
                }
                else {
                    attackers.push_back( &enemy );
                }
            }

            if ( &enemy == &self ) {
                break;
            }
        }

        // The weakest one can still strike, but not very hard.
        const int32_t maxDamage = world.depth > 3 ? 3 : 2;
        const auto weakest = std::min_element( attackers.begin(), attackers.end(),
                                               []( const Actor * left, const Actor * right ) { return left->intent.damage < right->intent.damage; } );
        const Actor * chosen = ( isBossAttacking || world.run.turns % 2 != 0 || weakest == attackers.end() ) ? nullptr : *weakest;

        for ( Actor * attacker : attackers ) {
            if ( attacker == chosen ) {
                attacker->intent.damage = std::min( attacker->intent.damage, maxDamage );
            }
            else {
                announceIdle( *attacker );
            }
        }
    }

    // Attacks along lines are not fair in narrow corridors, so shooters and runners have to come closer there.
    bool isFairShot( World & world, const Actor & self, const Actor & foe, const std::vector<Pos> & tiles )
    {
        return foe.id != heroId || getDistance( self.pos, foe.pos ) <= 1 || canHeroEscape( world, tiles, 1, &self );
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Actions

    // Announces a step in the given direction.
    void announceStep( Actor & self, const Pos & direction )
    {
        if ( direction == Pos{} ) {
            announceIdle( self );
            return;
        }

        self.facing = direction;
        announce( self, IntentType::MOVE, { self.pos + direction } );
    }

    // The next step to the target. It is possible to follow others, but nobody runs under blows on purpose.
    Pos findStep( World & world, const Actor & self, const Pos & target )
    {
        const auto isSuitable
            = [&world, &self]( const Pos & pos ) { return !isDangerous( world, pos, self ) && !isUnderAttack( world, pos, self ) && !isClaimed( world, pos, self ); };

        const Pos step = world.getStepTowards( self, target );
        if ( step != Pos{} && self.pos + step != target && ( isSuitable( self.pos + step ) || ( isDangerous( world, self.pos + step, self ) && world.chance( 30 ) ) ) ) {
            return step;
        }

        const int32_t distance = getDistance( self.pos, target );
        Pos best;

        for ( const Pos & direction : directions4 ) {
            const Pos next = self.pos + direction;
            if ( next == target || getDistance( next, target ) >= distance || !world.isPassable( next, self ) || !isSuitable( next ) ) {
                continue;
            }

            const Actor * other = world.getActorAt( next );
            if ( other == nullptr ) {
                return direction;
            }

            if ( other->id != heroId && other->intent.type == IntentType::MOVE ) {
                // The place is going to be free.
                best = direction;
            }
        }

        return best;
    }

    void approach( World & world, Actor & self, const Pos & target )
    {
        announceStep( self, findStep( world, self, target ) );
    }

    // Moves to a place from which it is possible to attack along a line, not closer than the given distance.
    void approachLine( World & world, Actor & self, const Pos & target, const int32_t minDistance, const int32_t maxDistance )
    {
        Pos best;
        int32_t bestDistance = std::numeric_limits<int32_t>::max();

        for ( const Pos & direction : directions4 ) {
            const Pos next = self.pos + direction;
            const int32_t distance = getDistance( next, target );

            if ( distance >= minDistance && distance < bestDistance && isGoodPlace( world, next, self ) && isAligned( world, next, target, maxDistance, self ) ) {
                best = direction;
                bestDistance = distance;
            }
        }

        if ( best != Pos{} ) {
            announceStep( self, best );
        }
        else {
            approach( world, self, target );
        }
    }

    // Goes through all announced tiles until something is on the way.
    bool walk( World & world, Actor & self, const Intent & intent, const int32_t moveKind = 0 )
    {
        bool isMoved = false;
        for ( const Pos & pos : intent.tiles ) {
            if ( !world.moveActor( self, pos, moveKind ) ) {
                break;
            }
            isMoved = true;
        }

        return isMoved;
    }

    void pushTarget( World & world, Actor & target, const Pos & direction, const int32_t distance )
    {
        if ( target.id == heroId ) {
            const Pos next = target.pos + direction;
            const TileType type = world.floor.at( next ).type;

            // Walls and spikes would add damage that nobody has announced. The hero must not leave a boss this way.
            if ( !world.isFree( next, target ) || type == TileType::SPIKES || ( type == TileType::CHASM && getBossKind( world.depth ) >= 0 ) ) {
                return;
            }

            world.push( target, direction, 1, maxChainDepth );
            return;
        }

        world.push( target, direction, distance, maxChainDepth );
    }

    // Returns true if a foe was hit.
    bool hitActor( World & world, Actor & self, Actor & target, const int32_t amount, const Pos & direction, const Blow & blow )
    {
        const bool isFoe = isFriend( self ) != isFriend( target );
        if ( !isFoe && isFriend( self ) ) {
            // The hero's friends are careful.
            return false;
        }

        Damage damage;
        damage.amount = amount;
        damage.element = blow.element;
        damage.sourceId = self.id;
        damage.direction = direction;

        if ( target.isBoss && !isFriend( self ) ) {
            // Nobody wants to make the boss angry.
            return false;
        }

        if ( amount > 0 && world.hurt( target, damage ) <= 0 && target.id == heroId ) {
            // The hero has dodged, so there are no other consequences.
            return true;
        }

        if ( target.isAlive() && blow.status != Status::COUNT ) {
            world.addStatus( target, blow.status, blow.turns );
        }

        if ( target.isAlive() && blow.push > 0 ) {
            pushTarget( world, target, direction, blow.push );
        }

        return isFoe;
    }

    // Hits everyone on the tiles. Returns true if a foe was among them.
    bool hitTiles( World & world, Actor & self, const std::vector<Pos> & tiles, const int32_t amount, const Blow & blow = {} )
    {
        std::vector<Actor *> targets;
        for ( const Pos & pos : tiles ) {
            Actor * target = world.getActorAt( pos );
            if ( target != nullptr && target->id != self.id && std::find( targets.begin(), targets.end(), target ) == targets.end() ) {
                targets.push_back( target );
            }
        }

        bool isFoeHit = false;
        for ( Actor * target : targets ) {
            if ( target->isAlive() && hitActor( world, self, *target, amount, getDirection( self.pos, target->pos ), blow ) ) {
                isFoeHit = true;
            }
        }

        return isFoeHit;
    }

    // A usual blow at one tile or several tiles nearby. The one who misses needs more time to recover.
    bool swing( World & world, Actor & self, const Intent & intent, const int32_t rest, const Blow & blow = {} )
    {
        if ( intent.tiles.empty() ) {
            return false;
        }

        addEffect( world, EventType::ATTACK, self, intent.tiles.front(), 0, blow.element );

        const bool isHit = hitTiles( world, self, intent.tiles, intent.damage, blow );
        self.timer = rest + ( isHit ? 0 : 1 );

        return isHit;
    }

    // Shoots along the announced line. Everybody is a target.
    bool shoot( World & world, Actor & self, const Intent & intent, const Projectile projectile, const bool isPiercing, const Blow & blow = {} )
    {
        if ( intent.tiles.empty() ) {
            return false;
        }

        std::vector<Pos> targets;
        Pos end = intent.tiles.back();

        for ( const Pos & pos : intent.tiles ) {
            const Actor * target = world.getActorAt( pos );
            if ( target == nullptr || target->id == self.id || ( isFriend( self ) && isFriend( *target ) ) ) {
                continue;
            }

            targets.push_back( pos );
            if ( !isPiercing ) {
                end = pos;
                break;
            }
        }

        addEffect( world, EventType::ATTACK, self, intent.tiles.front(), 0, blow.element );
        addEffect( world, EventType::PROJECTILE, self, end, static_cast<int32_t>( projectile ), blow.element );

        return hitTiles( world, self, targets, intent.damage, blow );
    }

    enum class DashResult : uint8_t
    {
        MISS,
        HIT,
        WALL
    };

    // Runs along the announced line until something is on the way.
    DashResult dash( World & world, Actor & self, const Intent & intent, const Blow & blow )
    {
        if ( intent.tiles.empty() || getDistance( self.pos, intent.tiles.front() ) != 1 ) {
            return DashResult::MISS;
        }

        const Pos direction = intent.tiles.front() - self.pos;
        Pos end = self.pos;
        Actor * target = nullptr;
        bool isFalling = false;

        for ( const Pos & pos : intent.tiles ) {
            target = world.getActorAt( pos );
            if ( target != nullptr ) {
                break;
            }

            if ( world.floor.at( pos ).type == TileType::CHASM && !self.isFlying ) {
                isFalling = true;
                break;
            }

            if ( !world.isPassable( pos, self ) ) {
                break;
            }

            end = pos;
        }

        world.moveActor( self, end, 1 );
        self.facing = direction;

        if ( isFalling ) {
            world.push( self, direction, 1, maxChainDepth );
            return DashResult::MISS;
        }

        if ( target != nullptr ) {
            world.nextStep();
            addEffect( world, EventType::ATTACK, self, target->pos );
            return hitActor( world, self, *target, intent.damage, direction, blow ) ? DashResult::HIT : DashResult::MISS;
        }

        return world.isOpaque( end + direction ) ? DashResult::WALL : DashResult::MISS;
    }

    // Runs away from the hero.
    void flee( World & world, Actor & self, const Pos & danger )
    {
        const Pos step = world.getStepAway( self, danger );
        if ( step != Pos{} ) {
            world.moveActor( self, self.pos + step );
        }

        announceStep( self, world.getStepAway( self, danger ) );
    }

    // Free places around the center, the closest to 'from' go first.
    std::vector<Pos> findPlaces( World & world, const Actor & self, const Pos & center, const int32_t minRange, const int32_t maxRange, const Pos & from,
                                 const int32_t maxFlight )
    {
        std::vector<Pos> result;

        for ( int32_t y = center.y - maxRange; y <= center.y + maxRange; ++y ) {
            for ( int32_t x = center.x - maxRange; x <= center.x + maxRange; ++x ) {
                const Pos pos{ x, y };
                if ( getRange( center, pos ) >= minRange && getRange( from, pos ) <= maxFlight && isGoodPlace( world, pos, self )
                     && world.floor.at( pos ).type != TileType::CHASM && world.hasLineOfSight( center, pos ) && world.hasLineOfSight( from, pos ) ) {
                    result.push_back( pos );
                }
            }
        }

        std::stable_sort( result.begin(), result.end(),
                          [&from]( const Pos & left, const Pos & right ) { return getDistance( from, left ) < getDistance( from, right ); } );

        return result;
    }

    const Pos & getRandomPlace( World & world, const std::vector<Pos> & places )
    {
        assert( !places.empty() );

        return places[static_cast<size_t>( world.random( 0, static_cast<int32_t>( places.size() ) - 1 ) )];
    }

    // The usual plan of those who fight hand to hand.
    void planMelee( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( getDistance( self.pos, foe->pos ) == 1 ) {
            announceAttack( world, self, { foe->pos }, foe->pos, self.damage );
        }
        else {
            approach( world, self, foe->pos );
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Real time

    // 24 directions, 15 degrees between them. The length of every one is 1000.
    Pos getCircleDirection( const int32_t index )
    {
        constexpr std::array<int32_t, 7> cosines{ 1000, 966, 866, 707, 500, 259, 0 };
        const int32_t angle = ( index % 24 + 24 ) % 24;
        const size_t part = static_cast<size_t>( angle % 6 );
        const Pos pos{ cosines[part], cosines[6 - part] };

        switch ( angle / 6 ) {
        case 0:
            return pos;
        case 1:
            return { -pos.y, pos.x };
        case 2:
            return { -pos.x, -pos.y };
        default:
            return { pos.y, -pos.x };
        }
    }

    // Every step of the angle is 15 degrees.
    Pos rotate( const Pos & way, const int32_t angle )
    {
        const Pos turn = getCircleDirection( angle );
        return { ( way.x * turn.x - way.y * turn.y ) / 1000, ( way.x * turn.y + way.y * turn.x ) / 1000 };
    }

    Pos getMiddle( const Pos & tile )
    {
        return { tile.x * shotTileSize + shotTileSize / 2, tile.y * shotTileSize + shotTileSize / 2 };
    }

    // The way of a shot which hits the one who keeps moving. 'lead' is how well the shooter guesses it, in percents.
    Pos aim( const World & world, const Actor & self, const Actor & foe, const int32_t speed, const int32_t lead )
    {
        const Pos from = getMiddle( self.pos );
        if ( foe.id != heroId ) {
            return getMiddle( foe.pos ) - from;
        }

        const Pos way = world.getHeroPlace() - from;
        const int32_t ticks = getRange( {}, way ) / std::max( speed, 1 );
        const Pos heroSpeed = world.getHeroSpeed();

        return { way.x + heroSpeed.x * ticks * lead / 100, way.y + heroSpeed.y * ticks * lead / 100 };
    }

    Shot makeShot( const Actor & self, const Projectile kind, const Element element = Element::PHYSICAL )
    {
        Shot shot;
        shot.kind = kind;
        shot.element = element;
        shot.sourceId = self.id;
        shot.isFriendly = isFriend( self );
        shot.place = getMiddle( self.pos );
        shot.damage = self.damage;

        return shot;
    }

    // Several shots at once, 'angle' is between two neighbours, see getCircleDirection().
    void shootFan( World & world, const Shot & shot, const Pos & way, const int32_t speed, const int32_t count, const int32_t angle )
    {
        for ( int32_t i = 0; i < count; ++i ) {
            // Two neighbours with an odd angle cannot be exactly around the middle, but nobody will notice it.
            world.addShot( shot, rotate( way, i * angle - ( count - 1 ) * angle / 2 ), speed );
        }
    }

    // In all directions. The first angle makes every ring different.
    void shootRing( World & world, const Shot & shot, const int32_t speed, const int32_t count, const int32_t firstAngle )
    {
        for ( int32_t i = 0; i < count; ++i ) {
            world.addShot( shot, getCircleDirection( firstAngle + i * 24 / count ), speed );
        }
    }

    bool canShoot( const World & world, const Actor & self, const Actor & foe, const int32_t range )
    {
        return getRange( self.pos, foe.pos ) <= range && !world.isOpaque( self.pos ) && world.hasLineOfSight( self.pos, foe.pos );
    }

    void announceShot( Actor & self, const Pos & target )
    {
        turnTo( self, target );
        announce( self, IntentType::AIM, { target }, self.damage );
    }

    // Keeps the given distance and goes around the foe. It is hard to catch and it avoids the lines where the hero can hit it.
    void circle( World & world, Actor & self, const Pos & center, const int32_t distance )
    {
        const int32_t side = self.id % 2 == 0 ? 1 : -1;
        const Pos way = self.pos - center;

        Pos best;
        int32_t bestScore = std::numeric_limits<int32_t>::max();

        for ( const Pos & direction : directions8 ) {
            const Pos next = self.pos + direction;
            const bool isDiagonal = direction.x != 0 && direction.y != 0;
            if ( ( isDiagonal && ( !self.isFlying || !world.hasLineOfSight( self.pos, next ) ) ) || !isGoodPlace( world, next, self )
                 || ( world.floor.at( next ).type == TileType::CHASM && !self.isFlying ) || !world.hasLineOfSight( next, center ) ) {
                continue;
            }

            int32_t score = std::abs( getRange( next, center ) - distance ) * 10 + world.random( 0, 3 );
            score -= ( way.x * direction.y - way.y * direction.x ) * side > 0 ? 5 : 0;
            score += next.x == center.x || next.y == center.y ? 3 : 0;
            if ( score < bestScore ) {
                bestScore = score;
                best = direction;
            }
        }

        if ( best == Pos{} ) {
            approach( world, self, center );
            return;
        }

        turnTo( self, center );
        announce( self, IntentType::MOVE, { self.pos + best } );
    }

    // Moves around the foe and shoots after several steps. 'phase' is the number of steps that are left.
    void fightFromAfar( World & world, Actor & self, const Actor & foe, const int32_t distance, const int32_t range, const int32_t minSteps, const int32_t maxSteps )
    {
        if ( !canShoot( world, self, foe, range ) ) {
            approach( world, self, foe.pos );
            return;
        }

        if ( self.phase > 0 ) {
            --self.phase;
            circle( world, self, foe.pos, distance );
            return;
        }

        self.phase = world.random( minSteps, maxSteps );
        announceShot( self, foe.pos );
    }

    // Everybody in a crowd comes from his own side.
    void surround( World & world, Actor & self, const Pos & target )
    {
        const int32_t distance = getDistance( self.pos, target );
        if ( distance > 2 && distance < 9 ) {
            const Pos place = target + directions4[static_cast<size_t>( self.id ) % directions4.size()] * 2;
            if ( place != self.pos && world.isPassable( place, self ) && !world.isOpaque( place ) && world.hasLineOfSight( target, place ) ) {
                const Pos step = findStep( world, self, place );
                if ( step != Pos{} ) {
                    announceStep( self, step );
                    return;
                }
            }
        }

        approach( world, self, target );
    }

    void fightInCrowd( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr || getDistance( self.pos, foe->pos ) == 1 ) {
            planMelee( world, self, previous );
        }
        else {
            surround( world, self, foe->pos );
        }
    }

    // A jump at the foe from afar. Everything around the place of the landing is hit.
    bool announceLeap( World & world, Actor & self, const Actor & foe )
    {
        const int32_t range = getRange( self.pos, foe.pos );
        if ( range < 2 || range > 5 || !world.hasLineOfSight( self.pos, foe.pos ) ) {
            return false;
        }

        std::vector<Pos> tiles = getSquare( world, foe.pos );
        if ( foe.id == heroId && !canHeroEscape( world, tiles, 1, &self ) ) {
            return false;
        }

        self.memory = foe.pos;
        announceAttack( world, self, std::move( tiles ), foe.pos, self.damage );
        return true;
    }

    void performLeap( World & world, Actor & self, const Intent & intent, const int32_t rest )
    {
        Pos landing = self.pos;
        int32_t bestDistance = getDistance( self.pos, self.memory );
        for ( const Pos & pos : intent.tiles ) {
            const int32_t distance = getDistance( pos, self.memory );
            if ( distance < bestDistance && world.isFree( pos, self ) && world.floor.at( pos ).type != TileType::CHASM ) {
                landing = pos;
                bestDistance = distance;
            }
        }

        world.moveActor( self, landing, 1 );
        world.nextStep();
        addEffect( world, EventType::EXPLOSION, self, self.memory, 1, Element::PHYSICAL, intent.tiles );
        addEffect( world, EventType::SHAKE, self, self.pos, 2 );
        hitTiles( world, self, intent.tiles, intent.damage, { Element::PHYSICAL, 1, Status::COUNT, 0 } );
        self.timer = rest;
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Crypt

    // Skeleton: every second turn it does nothing. The champion never rests after a step.
    void performSkeleton( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1 );
        }
    }

    // Zombie: strong, but it needs a whole turn to turn around.
    void performZombie( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK && intent.tiles.size() > 1 ) {
            const bool isHit = dash( world, self, intent, {} ) == DashResult::HIT;
            self.timer = isHit ? 1 : 2;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1 );
        }
    }

    // It does not need to turn around in the real time, but it falls forward with its whole body.
    void fightAsZombie( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr && isAligned( world, self.pos, foe->pos, 3, self ) ) {
            std::vector<Pos> tiles = getLine( world, self.pos, getDirection( self.pos, foe->pos ), 3 );
            if ( isFairShot( world, self, *foe, tiles ) ) {
                announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
                return;
            }
        }

        planMelee( world, self, previous );
    }

    void planZombie( World & world, Actor & self, const Intent & previous )
    {
        const Pos facing = self.facing;

        planMelee( world, self, previous );

        if ( self.facing != facing ) {
            announceIdle( self );
        }
    }

    // Plague zombie: weak, but leaves a poisonous cloud when it dies.
    void performPlagueZombie( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            // Two steps, then a pause.
            self.phase = ( self.phase + 1 ) % 2;
            self.timer = self.phase == 0 ? 1 : 0;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1 );
        }
    }

    void dieAsPlagueZombie( World & world, const Actor & self )
    {
        std::vector<Pos> tiles;
        for ( const int32_t radius : { 0, 1 } ) {
            for ( const Pos & pos : getRing( world, self.pos, radius ) ) {
                // The hero needs time to leave.
                if ( pos != world.hero.pos ) {
                    world.addPoison( pos, 5 );
                    tiles.push_back( pos );
                }
            }
        }

        addEffect( world, EventType::EXPLOSION, self, self.pos, 1, Element::POISON, std::move( tiles ) );
    }

    // Ghost: goes through walls and eats light. It is too shy to do anything while the hero looks at it, unless his torch is almost out.
    bool isGhostWatched( const World & world, const Actor & self )
    {
        if ( isFriend( self ) || world.torch <= maxTorch / 5 || getRange( self.pos, world.hero.pos ) > 14 ) {
            return false;
        }

        if ( world.isRealTime && world.isOpaque( self.pos ) ) {
            // Nobody can hit it there, so both of them would wait forever.
            return false;
        }

        const Pos way = self.pos - world.hero.pos;
        return way.x * world.hero.facing.x + way.y * world.hero.facing.y > 0;
    }

    void performGhost( World & world, Actor & self, const Intent & intent )
    {
        if ( isGhostWatched( world, self ) ) {
            return;
        }

        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK && swing( world, self, intent, 1 ) && contains( intent.tiles, world.hero.pos ) ) {
            world.addTorch( -10 );
            world.addFloatingText( world.hero.pos, _( "Your light!" ) );
        }
    }

    void planGhost( World & world, Actor & self, const Intent & previous )
    {
        if ( isGhostWatched( world, self ) ) {
            announceIdle( self );
            return;
        }

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr || !world.isOpaque( self.pos ) || getDistance( self.pos, foe->pos ) > 1 ) {
            planMelee( world, self, previous );
            return;
        }

        // It is impossible to hit somebody in a wall, so the ghost has to come out first.
        for ( const Pos & direction : directions4 ) {
            const Pos next = self.pos + direction;
            if ( getRange( next, foe->pos ) == 1 && isGoodPlace( world, next, self ) ) {
                announceStep( self, direction );
                return;
            }
        }

        announceIdle( self );
    }

    // Vampire: flies to the hero, drinks his blood and flies away.
    void performVampire( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 1 );

            if ( self.phase == 1 ) {
                self.phase = 0;
                self.timer = 1;
            }
        }
        else if ( intent.type == IntentType::ATTACK ) {
            if ( !swing( world, self, intent, 0 ) ) {
                self.timer = 2;
            }
            else if ( self.isAlive() ) {
                world.heal( self, 1 );
                self.phase = 1;
            }
        }
    }

    void planVampire( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( self.phase == 1 ) {
            const std::vector<Pos> places = findPlaces( world, self, foe->pos, 3, 5, self.pos, 4 );
            if ( !places.empty() ) {
                announce( self, IntentType::MOVE, { getRandomPlace( world, places ) } );
                return;
            }
            self.phase = 0;
        }

        if ( getDistance( self.pos, foe->pos ) > 1 && getRange( self.pos, foe->pos ) <= 5 ) {
            for ( const Pos & pos : findPlaces( world, self, foe->pos, 1, 1, self.pos, 5 ) ) {
                if ( getDistance( pos, foe->pos ) == 1 ) {
                    turnTo( self, foe->pos );
                    announce( self, IntentType::MOVE, { pos } );
                    return;
                }
            }
        }

        planMelee( world, self, previous );
    }

    // In the real time it circles around the hero before it comes down. 'memory.x' is the number of steps that are left.
    void fightAsVampire( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr && self.phase == 0 && self.memory.x > 0 && getRange( self.pos, foe->pos ) <= 6 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            --self.memory.x;
            circle( world, self, foe->pos, 3 );
            return;
        }

        if ( foe != nullptr && getDistance( self.pos, foe->pos ) == 1 && self.phase == 0 ) {
            self.memory.x = world.random( 2, 5 );
        }

        planVampire( world, self, previous );
    }

    // Mummy: throws its bandages along a line and pulls to itself the one who was caught. The cursed hero gets 1 more damage from every blow.
    constexpr int32_t bandageLength{ 3 };

    void performMummy( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
            return;
        }

        if ( intent.type != IntentType::ATTACK || intent.tiles.empty() ) {
            return;
        }

        const Pos direction = getDirection( self.pos, intent.tiles.front() );

        Actor * target = nullptr;
        for ( const Pos & pos : intent.tiles ) {
            target = world.getActorAt( pos );
            if ( target != nullptr ) {
                break;
            }
        }

        self.timer = 2;
        addEffect( world, EventType::ATTACK, self, intent.tiles.front() );
        addEffect( world, EventType::PROJECTILE, self, target == nullptr ? intent.tiles.back() : target->pos, static_cast<int32_t>( Projectile::BONE ) );

        if ( target == nullptr || !hitActor( world, self, *target, intent.damage, direction, { Element::PHYSICAL, 0, Status::MARK, 8 } ) ) {
            return;
        }

        self.timer = 1;

        // The one who has dodged is not cursed.
        for ( int32_t i = getDistance( self.pos, target->pos ); i > 1 && target->isAlive() && target->has( Status::MARK ); --i ) {
            pushTarget( world, *target, direction * -1, 1 );
        }
    }

    void planMummy( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( isAligned( world, self.pos, foe->pos, bandageLength, self ) ) {
            std::vector<Pos> tiles = getLine( world, self.pos, getDirection( self.pos, foe->pos ), bandageLength );
            if ( isFairShot( world, self, *foe, tiles ) ) {
                announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
                return;
            }
        }

        approachLine( world, self, foe->pos, 1, bandageLength );
    }

    void fightAsMummy( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( canShoot( world, self, *foe, 4 ) ) {
            announceShot( self, foe->pos );
        }
        else {
            approach( world, self, foe->pos );
        }
    }

    void shootBandage( World & world, Actor & self )
    {
        constexpr int32_t speed{ 290 };

        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr ) {
            Shot shot = makeShot( self, Projectile::BONE );
            shot.status = Status::MARK;
            shot.statusTurns = 8;
            shot.push = -2;
            shot.life = shotTileSize * 5 / speed;
            world.addShot( shot, aim( world, self, *foe, speed, 40 ), speed );
        }
        self.timer = 3;
    }

    // Lich: stands still and throws clouds with the size of 3x3 tiles.
    void performLich( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK && !intent.tiles.empty() ) {
            const Pos center = self.memory;

            addEffect( world, EventType::ATTACK, self, center );
            addEffect( world, EventType::PROJECTILE, self, center, static_cast<int32_t>( Projectile::MAGIC ), Element::POISON );
            addEffect( world, EventType::EXPLOSION, self, center, 1, Element::POISON, intent.tiles );
            hitTiles( world, self, intent.tiles, intent.damage, { Element::POISON, 0, Status::COUNT, 0 } );

            self.timer = 2;
        }
    }

    // Chooses the center of an area which covers the target but leaves a way out.
    bool findAreaCenter( World & world, const Actor & self, const Pos & target, const int32_t steps, Pos & center )
    {
        std::vector<Pos> centers;
        for ( int32_t y = -1; y <= 1; ++y ) {
            for ( int32_t x = -1; x <= 1; ++x ) {
                const Pos pos = target + Pos{ x, y };
                const std::vector<Pos> tiles = getSquare( world, pos );
                if ( !world.isOpaque( pos ) && contains( tiles, target ) && canHeroEscape( world, tiles, steps, &self ) ) {
                    centers.push_back( pos );
                }
            }
        }

        if ( centers.empty() ) {
            return false;
        }

        center = getRandomPlace( world, centers );
        return true;
    }

    void planLich( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( getRange( self.pos, foe->pos ) <= 7 && world.hasLineOfSight( self.pos, foe->pos ) && findAreaCenter( world, self, foe->pos, 1, self.memory ) ) {
            announceAttack( world, self, getSquare( world, self.memory ), foe->pos, self.damage );
            return;
        }

        if ( getRange( self.pos, foe->pos ) > 3 ) {
            approach( world, self, foe->pos );
        }
        else {
            announceIdle( self );
        }
    }

    // Clouds and bolts one after another. It steps back from those who come close.
    void fightAsLich( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr || self.phase % 2 == 0 ) {
            ++self.phase;
            planLich( world, self, previous );
            return;
        }

        ++self.phase;
        if ( getRange( self.pos, foe->pos ) < 3 ) {
            circle( world, self, foe->pos, 4 );
        }
        else if ( canShoot( world, self, *foe, 7 ) ) {
            announceShot( self, foe->pos );
        }
        else {
            approach( world, self, foe->pos );
        }
    }

    void shootDeath( World & world, Actor & self )
    {
        constexpr int32_t speed{ 190 };

        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr ) {
            shootFan( world, makeShot( self, Projectile::MAGIC, Element::POISON ), aim( world, self, *foe, speed, 0 ), speed, 3, 2 );
        }
        self.timer = 2;
    }

    // Dwarf: nothing goes through its shield from the front, but the shield is down while it recovers from a blow. The phase is 1 at this time.
    void performDwarf( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1 );
            self.phase = 1;
        }
    }

    void planDwarf( World & world, Actor & self, const Intent & previous )
    {
        self.phase = 0;
        planMelee( world, self, previous );
    }

    bool isBehindShield( const Actor & self, const Damage & damage )
    {
        return self.kind == DWARF && self.phase == 0 && !isUnable( self ) && damage.element == Element::PHYSICAL && damage.direction == self.facing * -1;
    }

    // Druid: calls the dead from the ground, but nobody can appear under somebody's feet. All of them fall apart together with the druid.
    // 'phase' is the number of the dead who were called.
    void performDruid( World & world, Actor & self, const Intent & intent )
    {
        constexpr int32_t maxCount{ 6 };

        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1 );
        }
        else if ( intent.type == IntentType::SPECIAL ) {
            addEffect( world, EventType::ATTACK, self, intent.tiles.empty() ? self.pos : intent.tiles.front(), 0, Element::POISON );

            for ( const Pos & pos : intent.tiles ) {
                if ( self.phase < maxCount && world.isFree( pos, self ) ) {
                    ++self.phase;
                    world.spawnEnemy( BONES, pos, self.isAlly );
                }
            }
            self.timer = 2;
        }
    }

    void planDruid( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        const int32_t count = static_cast<int32_t>(
            std::count_if( world.enemies.begin(), world.enemies.end(), []( const Actor & other ) { return other.isAlive() && other.kind == BONES; } ) );

        if ( count < 3 && self.phase < 6 && getRange( self.pos, foe->pos ) <= 7 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            // Close to the foe, but not next to him.
            std::vector<Pos> places = findPlaces( world, self, foe->pos, 2, 3, self.pos, 6 );
            if ( !places.empty() ) {
                turnTo( self, foe->pos );
                announce( self, IntentType::SPECIAL, { getRandomPlace( world, places ) } );
                return;
            }
        }

        if ( getDistance( self.pos, foe->pos ) == 1 || self.phase >= 6 ) {
            planMelee( world, self, previous );
        }
        else if ( getRange( self.pos, foe->pos ) > 5 ) {
            approach( world, self, foe->pos );
        }
        else {
            announceIdle( self );
        }
    }

    void dieAsDruid( World & world, const Actor & self )
    {
        if ( std::any_of( world.enemies.begin(), world.enemies.end(),
                          [&self]( const Actor & other ) { return other.isAlive() && other.kind == DRUID && other.id != self.id; } ) ) {
            return;
        }

        for ( Actor & other : world.enemies ) {
            if ( other.isAlive() && other.kind == BONES && other.isAlly == self.isAlly ) {
                Damage damage;
                damage.amount = other.hp;
                damage.depth = maxChainDepth;
                world.hurt( other, damage );
            }
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Warrens

    // Goblin: runs and hits, there are many of them. The champion runs twice as fast.
    void performGoblin( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 0 );
        }
    }

    // Rogue: strikes from the corner, where it is hard to hit it, steals gold and runs away. Jumps aside after every wound.
    void performRogue( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            const bool isHeroTarget = contains( intent.tiles, world.hero.pos );
            if ( swing( world, self, intent, 0 ) && isHeroTarget && self.isAlive() ) {
                const int32_t stolen = std::min( world.gold, 5 + world.depth * 2 );
                if ( stolen > 0 ) {
                    world.gold -= stolen;
                    self.memory.x += stolen;
                    world.addFloatingText( world.hero.pos, _( "Stolen!" ) );

                    self.phase = 8;
                    self.timer = 0;
                }
            }
        }
    }

    void planRogue( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( self.phase > 0 ) {
            --self.phase;
            announceStep( self, world.getStepAway( self, foe->pos ) );
            return;
        }

        if ( getRange( self.pos, foe->pos ) == 1 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            announceAttack( world, self, { foe->pos }, foe->pos, self.damage );
            return;
        }

        for ( const Pos & direction : directions4 ) {
            const Pos next = self.pos + direction;
            if ( getDistance( next, foe->pos ) == 2 && getRange( next, foe->pos ) == 1 && isGoodPlace( world, next, self ) ) {
                announceStep( self, direction );
                return;
            }
        }

        approach( world, self, foe->pos );
    }

    void hurtRogue( World & world, Actor & self, const Damage & damage )
    {
        if ( damage.sourceId == 0 || isUnable( self ) || damage.direction == Pos{} ) {
            return;
        }

        std::vector<Pos> places;
        for ( const Pos & direction : { Pos{ damage.direction.y, damage.direction.x }, Pos{ -damage.direction.y, -damage.direction.x } } ) {
            if ( isGoodPlace( world, self.pos + direction, self ) ) {
                places.push_back( self.pos + direction );
            }
        }

        if ( !places.empty() ) {
            world.moveActor( self, getRandomPlace( world, places ), 1 );
            announceIdle( self );
        }
    }

    void dieAsRogue( World & world, const Actor & self )
    {
        if ( self.memory.x > 0 ) {
            Pickup pickup;
            pickup.type = PickupType::GOLD;
            pickup.pos = self.pos;
            pickup.value = self.memory.x * 3 / 2;
            world.addPickup( pickup );
        }
    }

    // Orc: shoots along rows and columns. The arrow of the champion goes through everyone.
    void performOrc( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            shoot( world, self, intent, Projectile::ARROW, false );
            self.timer = 2;
        }
    }

    void planOrc( World & world, Actor & self, const Intent & /* previous */ )
    {
        constexpr int32_t range{ 6 };

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( isAligned( world, self.pos, foe->pos, range, self )
                  && isFairShot( world, self, *foe, getLine( world, self.pos, getDirection( self.pos, foe->pos ), range ) ) ) {
            announceAttack( world, self, getLine( world, self.pos, getDirection( self.pos, foe->pos ), range ), foe->pos, self.damage );
        }
        else {
            approachLine( world, self, foe->pos, 2, range );
        }
    }

    // In the real time it keeps its distance and shoots at the place where the hero is going to be.
    void fightAsOrc( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        fightFromAfar( world, self, *foe, 4, 7, 1, 3 );
    }

    void shootArrow( World & world, Actor & self )
    {
        constexpr int32_t speed{ 270 };

        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr ) {
            world.addShot( makeShot( self, Projectile::ARROW ), aim( world, self, *foe, speed, world.random( 30, 100 ) ), speed );
        }
        self.timer = 1;
    }

    // Wolf: looks for a straight way to the hero, crouches and dashes. If it misses, it turns around and dashes back. The phase is 1 before the second dash.
    constexpr int32_t wolfRange{ 4 };

    void performWolf( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            const bool isHit = dash( world, self, intent, {} ) == DashResult::HIT;

            self.phase = ( isHit || self.phase == 1 ) ? 0 : 1;
            self.timer = self.phase == 1 ? 0 : ( isHit ? 1 : 3 );
        }
    }

    void planWolf( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( self.phase == 1 ) {
            std::vector<Pos> tiles = getLine( world, self.pos, self.facing * -1, wolfRange );
            const bool isClose = std::any_of( tiles.begin(), tiles.end(), [foe]( const Pos & pos ) { return getDistance( pos, foe->pos ) <= 1; } );

            if ( isClose && isFairShot( world, self, *foe, tiles ) ) {
                const Pos end = tiles.back();
                announceAttack( world, self, std::move( tiles ), end, self.damage );
            }
            else {
                self.phase = 0;
                self.timer = 1;
                announceIdle( self );
            }
            return;
        }

        if ( isAligned( world, self.pos, foe->pos, wolfRange, self )
             && isFairShot( world, self, *foe, getLine( world, self.pos, getDirection( self.pos, foe->pos ), wolfRange ) ) ) {
            announceAttack( world, self, getLine( world, self.pos, getDirection( self.pos, foe->pos ), wolfRange ), foe->pos, self.damage );
        }
        else {
            approachLine( world, self, foe->pos, 1, wolfRange );
        }
    }

    // Boar: runs until it hits something. A wall stuns it.
    void performBoar( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK && !intent.tiles.empty() ) {
            const Pos direction = intent.tiles.front() - self.pos;
            const DashResult result = dash( world, self, intent, { Element::PHYSICAL, 2, Status::COUNT, 0 } );
            if ( !self.isAlive() ) {
                return;
            }

            if ( result != DashResult::WALL ) {
                self.timer = 2;
                return;
            }

            world.nextStep();
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
            world.addStatus( self, Status::STUN, 3 );

            Cell & cell = world.floor.at( self.pos + direction );
            if ( cell.type == TileType::CRACKED_WALL ) {
                cell.type = TileType::DOORWAY;
                addEffect( world, EventType::WALL_BROKEN, self, self.pos + direction );
            }
        }
    }

    void planBoar( World & world, Actor & self, const Intent & /* previous */ )
    {
        constexpr int32_t range{ 8 };

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( isAligned( world, self.pos, foe->pos, range, self )
                  && isFairShot( world, self, *foe, getLine( world, self.pos, getDirection( self.pos, foe->pos ), range ) ) ) {
            std::vector<Pos> tiles;
            for ( const Pos & pos : getLine( world, self.pos, getDirection( self.pos, foe->pos ), 12 ) ) {
                tiles.push_back( pos );
                if ( world.floor.at( pos ).type == TileType::CHASM ) {
                    break;
                }
            }
            announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
        }
        else {
            approachLine( world, self, foe->pos, 1, range );
        }
    }

    // Ogre: a heavy blow at three tiles in front of it, then a long rest.
    void performOgre( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            if ( intent.tiles.size() > 3 ) {
                performLeap( world, self, intent, 3 );
                return;
            }

            swing( world, self, intent, 2, { Element::PHYSICAL, 1, Status::COUNT, 0 } );
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
        }
    }

    void planOgre( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( getDistance( self.pos, foe->pos ) == 1 ) {
            const Pos direction = getDirection( self.pos, foe->pos );
            std::vector<Pos> tiles = getArc( world, self.pos, direction );
            announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
        }
        else {
            approach( world, self, foe->pos );
        }
    }

    // It is too slow for those who run, so it jumps. 'phase' is the number of steps before the next jump.
    void fightAsOgre( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr && getDistance( self.pos, foe->pos ) > 1 && --self.phase < 0 && announceLeap( world, self, *foe ) ) {
            self.phase = world.random( 3, 5 );
            return;
        }

        planOgre( world, self, previous );
    }

    // Troll: throws rocks from afar and heals quickly when nobody has wounded it for several turns. Fire and poison do not let it heal.
    void performTroll( World & world, Actor & self, const Intent & intent )
    {
        if ( self.has( Status::BURNING ) || self.has( Status::POISON ) ) {
            self.phase = 0;
        }
        else if ( self.hp < self.maxHp && ++self.phase > 5 ) {
            world.heal( self, 1 );
        }

        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK && !intent.tiles.empty() ) {
            const Pos target = intent.tiles.front();
            const bool isThrown = getDistance( self.pos, target ) > 1;
            if ( isThrown ) {
                addEffect( world, EventType::PROJECTILE, self, target, static_cast<int32_t>( Projectile::ROCK ) );
            }
            swing( world, self, intent, isThrown ? 2 : 1, { Element::PHYSICAL, 1, Status::COUNT, 0 } );
        }
    }

    void hurtTroll( World & /* world */, Actor & self, const Damage & /* damage */ )
    {
        self.phase = 0;
    }

    void planTroll( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr && getRange( self.pos, foe->pos ) <= 6 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            announceAttack( world, self, { foe->pos }, foe->pos, self.damage );
        }
        else {
            planMelee( world, self, previous );
        }
    }

    void fightAsTroll( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr && getDistance( self.pos, foe->pos ) > 1 && canShoot( world, self, *foe, 7 ) && world.chance( 55 ) ) {
            announceShot( self, foe->pos );
        }
        else {
            planMelee( world, self, previous );
        }
    }

    // The rock breaks when it hits a wall.
    void shootRock( World & world, Actor & self )
    {
        constexpr int32_t speed{ 220 };

        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr ) {
            Shot shot = makeShot( self, Projectile::ROCK );
            shot.radius = 110;
            shot.push = 1;
            shot.splinters = 8;
            world.addShot( shot, aim( world, self, *foe, speed, 50 ), speed );
        }
        self.timer = 2;
    }

    // Unicorn: jumps like a knight in chess.
    constexpr std::array<Pos, 8> knightMoves{ { { 1, -2 }, { 2, -1 }, { 2, 1 }, { 1, 2 }, { -1, 2 }, { -2, 1 }, { -2, -1 }, { -1, -2 } } };

    bool isKnightMove( const Pos & from, const Pos & to )
    {
        return getDistance( from, to ) == 3 && getRange( from, to ) == 2;
    }

    void performUnicorn( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.tiles.empty() ) {
            return;
        }

        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 1 );

            // It does not rest when the next jump can hit somebody.
            const Actor * foe = findFoe( world, self );
            self.timer = ( foe != nullptr && isKnightMove( self.pos, foe->pos ) ) ? 0 : 1;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            const Pos target = intent.tiles.front();
            swing( world, self, intent, 1 );
            // It lands on the empty place next to the one who has stepped aside.
            world.moveActor( self, target, 1 );
        }
    }

    void planUnicorn( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( isKnightMove( self.pos, foe->pos ) && world.hasLineOfSight( self.pos, foe->pos ) ) {
            std::vector<Pos> tiles{ foe->pos };
            announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
            return;
        }

        std::vector<Pos> best;
        int32_t bestScore = std::numeric_limits<int32_t>::max();

        for ( const Pos & move : knightMoves ) {
            const Pos next = self.pos + move;
            if ( !isGoodPlace( world, next, self ) || !world.hasLineOfSight( self.pos, next ) || world.floor.at( next ).type == TileType::CHASM ) {
                continue;
            }

            const int32_t score = isKnightMove( next, foe->pos ) ? 0 : getDistance( next, foe->pos );
            if ( score < bestScore ) {
                bestScore = score;
                best.clear();
            }
            if ( score == bestScore ) {
                best.push_back( next );
            }
        }

        if ( best.empty() ) {
            approach( world, self, foe->pos );
            return;
        }

        const Pos next = getRandomPlace( world, best );
        turnTo( self, next );
        announce( self, IntentType::MOVE, { next } );
    }

    // Centaur: shoots only along diagonals and gallops away from those who come close.
    constexpr int32_t centaurRange{ 5 };

    bool isOnDiagonal( World & world, const Pos & from, const Pos & to, const Actor & self )
    {
        const int32_t range = getRange( from, to );
        if ( range == 0 || range > centaurRange || std::abs( from.x - to.x ) != std::abs( from.y - to.y ) ) {
            return false;
        }

        const Pos direction{ ( to.x - from.x ) / range, ( to.y - from.y ) / range };
        for ( int32_t i = 1; i < range; ++i ) {
            const Pos pos = from + direction * i;
            const Actor * other = world.getActorAt( pos );
            if ( world.isOpaque( pos ) || ( other != nullptr && other->id != self.id ) ) {
                return false;
            }
        }

        return true;
    }

    void performCentaur( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            shoot( world, self, intent, Projectile::ARROW, false );
            self.timer = 1;
        }
    }

    void planCentaur( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( isOnDiagonal( world, self.pos, foe->pos, self ) ) {
            const int32_t range = getRange( self.pos, foe->pos );
            const Pos direction{ ( foe->pos.x - self.pos.x ) / range, ( foe->pos.y - self.pos.y ) / range };
            std::vector<Pos> tiles = getLine( world, self.pos, direction, centaurRange );
            if ( isFairShot( world, self, *foe, tiles ) ) {
                announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
                return;
            }
        }

        // A neighbour tile is always one step away from a diagonal.
        Pos best;
        int32_t bestScore = std::numeric_limits<int32_t>::max();
        for ( const Pos & direction : directions4 ) {
            const Pos next = self.pos + direction;
            if ( isGoodPlace( world, next, self ) && isOnDiagonal( world, next, foe->pos, self ) ) {
                const int32_t score = std::abs( getRange( next, foe->pos ) - 3 );
                if ( score < bestScore ) {
                    bestScore = score;
                    best = direction;
                }
            }
        }

        if ( best != Pos{} ) {
            announceStep( self, best );
        }
        else {
            planMelee( world, self, previous );
        }
    }

    // In the real time it gallops around the hero and shoots three arrows at once. There is a way between them.
    void fightAsCentaur( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        fightFromAfar( world, self, *foe, 5, 8, 3, 6 );
    }

    void shootVolley( World & world, Actor & self )
    {
        constexpr int32_t speed{ 250 };

        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr ) {
            shootFan( world, makeShot( self, Projectile::ARROW ), aim( world, self, *foe, speed, 60 ), speed, 3, 2 );
        }
        self.timer = 1;
    }

    // Nomad: rides past the hero and cuts at both sides of its way. The horse stops if somebody stands in front of it. 'memory' is the end of the way.
    constexpr int32_t nomadRange{ 5 };

    // Returns tiles on both sides of the way.
    std::vector<Pos> getSides( const World & world, const Pos & from, const Pos & direction, const int32_t length )
    {
        const Pos side{ direction.y, direction.x };

        std::vector<Pos> result;
        for ( int32_t i = 1; i <= length; ++i ) {
            for ( const Pos & pos : { from + direction * i + side, from + direction * i - side } ) {
                if ( !world.isOpaque( pos ) ) {
                    result.push_back( pos );
                }
            }
        }

        return result;
    }

    // How far the rider has to go to pass the target. Returns 0 if it is not possible.
    int32_t getRideLength( World & world, const Actor & self, const Pos & from, const Pos & direction, const Pos & target )
    {
        const Pos way = target - from;
        const int32_t forward = way.x * direction.x + way.y * direction.y;
        const int32_t sideways = std::abs( way.x * direction.y ) + std::abs( way.y * direction.x );
        if ( sideways != 1 || forward < 1 || forward >= nomadRange ) {
            return 0;
        }

        int32_t length = 0;
        for ( int32_t i = 1; i <= forward + 1; ++i ) {
            const Pos pos = from + direction * i;
            if ( !world.isPassable( pos, self ) || isDangerous( world, pos, self ) || ( pos != self.pos && world.getActorAt( pos ) != nullptr ) ) {
                break;
            }
            length = i;
        }

        return length >= forward ? length : 0;
    }

    void performNomad( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            return;
        }

        if ( intent.type != IntentType::ATTACK || intent.tiles.empty() ) {
            return;
        }

        if ( self.memory == self.pos ) {
            swing( world, self, intent, 1 );
            return;
        }

        const Pos start = self.pos;
        const Pos direction = getDirection( self.pos, self.memory );
        const int32_t length = getDistance( self.pos, self.memory );

        int32_t passed = 0;
        while ( passed < length && world.isFree( start + direction * ( passed + 1 ), self ) ) {
            ++passed;
        }

        if ( passed > 0 ) {
            world.moveActor( self, start + direction * passed, 1 );
            world.nextStep();
        }
        self.facing = direction;

        const bool isStopped = passed < length && world.getActorAt( start + direction * ( passed + 1 ) ) != nullptr;
        const bool isHit = hitTiles( world, self, getSides( world, start, direction, passed ), intent.damage );

        self.timer = isHit ? 1 : 2;
        if ( isStopped && self.isAlive() ) {
            world.addFloatingText( self.pos, _( "Stopped!" ) );
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
            world.addStatus( self, Status::STUN, 3 );
        }
    }

    void planNomad( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        for ( const Pos & direction : directions4 ) {
            const int32_t length = getRideLength( world, self, self.pos, direction, foe->pos );
            if ( length == 0 ) {
                continue;
            }

            std::vector<Pos> tiles = getSides( world, self.pos, direction, length );
            if ( isFairShot( world, self, *foe, tiles ) ) {
                self.memory = self.pos + direction * length;
                announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
                self.facing = direction;
                return;
            }
        }

        // Looks for a place to start from.
        Pos best;
        int32_t bestDistance = std::numeric_limits<int32_t>::max();
        for ( const Pos & step : directions4 ) {
            const Pos next = self.pos + step;
            const int32_t distance = getDistance( next, foe->pos );
            if ( distance >= bestDistance || !isGoodPlace( world, next, self ) ) {
                continue;
            }

            if ( std::any_of( directions4.begin(), directions4.end(),
                              [&world, &self, &next, foe]( const Pos & direction ) { return getRideLength( world, self, next, direction, foe->pos ) > 0; } ) ) {
                best = step;
                bestDistance = distance;
            }
        }

        if ( best != Pos{} ) {
            announceStep( self, best );
            return;
        }

        // It is too narrow here.
        self.memory = self.pos;
        planMelee( world, self, previous );
    }

    // Halfling: throws bombs, and they do not care who stands there.
    void performHalfling( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1 );
        }
        else if ( intent.type == IntentType::SPECIAL && !intent.tiles.empty() ) {
            const Pos target = self.memory;
            addEffect( world, EventType::ATTACK, self, target );
            addEffect( world, EventType::PROJECTILE, self, target, static_cast<int32_t>( Projectile::ROCK ) );

            // The current turn is also counted. The hero gets a half of the damage.
            world.bombs.push_back( { target, 3, 1, 2 + self.damage * 2 } );
            self.timer = 4;
        }
    }

    void planHalfling( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        const int32_t range = getRange( self.pos, foe->pos );
        if ( range >= 2 && range <= 6 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            const std::vector<Pos> tiles = getSquare( world, foe->pos );
            if ( foe->id != heroId || canHeroEscape( world, tiles, 2, &self ) ) {
                self.memory = foe->pos;
                turnTo( self, foe->pos );
                announce( self, IntentType::SPECIAL, { foe->pos } );
                return;
            }
        }

        if ( range <= 2 && world.chance( 50 ) ) {
            announceStep( self, world.getStepAway( self, foe->pos ) );
        }
        else {
            planMelee( world, self, previous );
        }
    }

    // Roc: the wind from its wings carries away everybody in front of it, other monsters as well.
    constexpr int32_t windLength{ 5 };

    void performRoc( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 1 );
            self.timer = 1;
            return;
        }

        if ( intent.type != IntentType::ATTACK || intent.tiles.empty() ) {
            return;
        }

        const Pos direction = intent.tiles.front() - self.pos;
        self.timer = 2;

        addEffect( world, EventType::ATTACK, self, intent.tiles.front() );
        addEffect( world, EventType::EXPLOSION, self, self.pos + direction * 2, 1, Element::PHYSICAL, intent.tiles );
        addEffect( world, EventType::SHAKE, self, self.pos, 1 );

        // Those who are far away go first, otherwise they would stop the others.
        std::vector<Actor *> targets;
        for ( const Pos & pos : intent.tiles ) {
            Actor * target = world.getActorAt( pos );
            if ( target != nullptr && target->id != self.id && std::find( targets.begin(), targets.end(), target ) == targets.end() ) {
                targets.push_back( target );
            }
        }

        std::stable_sort( targets.begin(), targets.end(),
                          [&self]( const Actor * left, const Actor * right ) { return getDistance( self.pos, left->pos ) > getDistance( self.pos, right->pos ); } );

        for ( Actor * target : targets ) {
            // The wind itself hurts only the foes.
            const bool isFoe = isFriend( self ) != isFriend( *target );
            for ( int32_t i = 0; i < 2 && target->isAlive() && world.state == RunState::PLAYING; ++i ) {
                hitActor( world, self, *target, isFoe && i == 0 ? intent.damage : 0, direction, { Element::PHYSICAL, 1, Status::COUNT, 0 } );
            }
        }
    }

    void planRoc( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        const Pos direction = getDirection( self.pos, foe->pos );
        std::vector<Pos> tiles = getBreath( world, self.pos, direction, windLength );
        if ( contains( tiles, foe->pos ) && isFairShot( world, self, *foe, tiles ) ) {
            announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
            return;
        }

        planMelee( world, self, previous );
        if ( self.intent.type == IntentType::ATTACK ) {
            // The beak is also dangerous, but there is no place for the wings.
            announceIdle( self );
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Furnace

    // Sprite: moves and stings only diagonally, so it has to be caught when it is on a straight line.
    void performSprite( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 1 );
            // Two moves, then a pause.
            self.phase = ( self.phase + 1 ) % 2;
            self.timer = self.phase == 0 ? 1 : 0;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 0 );
        }
    }

    void planSprite( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        const auto isDiagonal = []( const Pos & from, const Pos & to ) { return getDistance( from, to ) == 2 && getRange( from, to ) == 1; };

        if ( isDiagonal( self.pos, foe->pos ) ) {
            announceAttack( world, self, { foe->pos }, foe->pos, self.damage );
            return;
        }

        std::vector<Pos> best;
        int32_t bestScore = std::numeric_limits<int32_t>::max();

        for ( const Pos & direction : directions8 ) {
            const Pos next = self.pos + direction;
            if ( direction.x == 0 || direction.y == 0 || !isGoodPlace( world, next, self ) || !world.hasLineOfSight( self.pos, next ) ) {
                continue;
            }

            const int32_t score = isDiagonal( next, foe->pos ) ? 0 : getRange( next, foe->pos ) * 2 + world.random( 0, 1 );
            if ( score < bestScore ) {
                bestScore = score;
                best.clear();
            }
            if ( score == bestScore ) {
                best.push_back( next );
            }
        }

        // Diagonal moves lead only to a half of all tiles like on a chessboard, so sometimes it has to change their colour.
        if ( getDistance( self.pos, foe->pos ) % 2 != 0 && getRange( self.pos, foe->pos ) <= 2 && world.chance( 30 ) ) {
            for ( const Pos & direction : directions4 ) {
                if ( isDiagonal( self.pos + direction, foe->pos ) && isGoodPlace( world, self.pos + direction, self ) ) {
                    announceStep( self, direction );
                    return;
                }
            }
        }

        if ( best.empty() || getDistance( self.pos, foe->pos ) > 8 ) {
            // Doors and corridors are too narrow for diagonal moves.
            approach( world, self, foe->pos );
            return;
        }

        turnTo( self, foe->pos );
        announce( self, IntentType::MOVE, { getRandomPlace( world, best ) } );
    }

    // Gargoyle: a statue until the hero comes close, then it dives from two tiles away in any direction. The phase is 0 for a statue.
    void performGargoyle( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 1 );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK && !intent.tiles.empty() ) {
            const Pos target = intent.tiles.front();

            if ( getRange( self.pos, target ) > 1 ) {
                Pos landing = self.pos;
                for ( const Pos & pos : findPlaces( world, self, target, 1, 1, self.pos, 2 ) ) {
                    landing = pos;
                    break;
                }
                world.moveActor( self, landing, 1 );
            }

            swing( world, self, intent, 1 );
        }
    }

    void planGargoyle( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        const int32_t range = getRange( self.pos, foe->pos );

        if ( self.phase == 0 ) {
            if ( range > 2 ) {
                announceIdle( self );
                return;
            }

            self.phase = 1;
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
        }

        if ( range <= 2 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            announceAttack( world, self, { foe->pos }, foe->pos, self.damage );
            return;
        }

        // It flies two tiles at once.
        planMelee( world, self, previous );
        if ( self.intent.type == IntentType::MOVE ) {
            const Pos first = self.intent.tiles.front();
            for ( const Pos & direction : directions4 ) {
                const Pos second = first + direction;
                if ( getDistance( second, foe->pos ) < getDistance( first, foe->pos ) && isGoodPlace( world, second, self ) ) {
                    self.intent.tiles.push_back( second );
                    break;
                }
            }
        }
    }

    void hurtGargoyle( World & /* world */, Actor & self, const Damage & /* damage */ )
    {
        self.phase = 1;
    }

    // Fire elemental: leaves fire behind.
    void performFireElemental( World & world, Actor & self, const Intent & intent )
    {
        const Pos from = self.pos;

        if ( intent.type == IntentType::MOVE ) {
            if ( walk( world, self, intent ) ) {
                world.addFire( from, 3 );
            }
            // Three steps, then a pause.
            self.phase = ( self.phase + 1 ) % 3;
            self.timer = self.phase == 0 ? 1 : 0;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 0, { Element::FIRE, 0, Status::BURNING, 1 } );
        }
    }

    // In the real time it also stops for a moment and throws fire in four directions. 'timer' is not used by it, 'memory.x' is the number of steps before that.
    void fightAsFireElemental( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe != nullptr && getDistance( self.pos, foe->pos ) > 1 && --self.memory.x < 0 && canShoot( world, self, *foe, 7 ) ) {
            self.memory.x = world.random( 4, 7 );
            announceShot( self, foe->pos );
            return;
        }

        fightInCrowd( world, self, previous );
    }

    void shootFlames( World & world, Actor & self )
    {
        // Along rows and columns, then along diagonals.
        self.memory.y = 1 - self.memory.y;
        shootRing( world, makeShot( self, Projectile::FIREBALL, Element::FIRE ), 210, 4, self.memory.y == 0 ? 0 : 3 );
        self.timer = 0;
    }

    // Earth elemental: a shock wave in the shape of a ring: either everything next to it or everything two tiles away.
    void performEarthElemental( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            addEffect( world, EventType::EXPLOSION, self, self.pos, 1, Element::PHYSICAL, intent.tiles );
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
            swing( world, self, intent, 2 );
        }
    }

    void planEarthElemental( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        const int32_t range = foe == nullptr ? 0 : getRange( self.pos, foe->pos );

        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( range <= 2 && world.hasLineOfSight( self.pos, foe->pos ) ) {
            announceAttack( world, self, getRing( world, self.pos, range ), foe->pos, self.damage );
        }
        else {
            approach( world, self, foe->pos );
        }
    }

    // Air elemental: appears on the same line with the hero and strikes along its row and column.
    std::vector<Pos> getCross( const World & world, const Pos & center, const int32_t length, const bool isDiagonal )
    {
        std::vector<Pos> result;
        for ( const Pos & direction : directions8 ) {
            if ( ( direction.x != 0 && direction.y != 0 ) == isDiagonal ) {
                const std::vector<Pos> line = getLine( world, center, direction, length );
                result.insert( result.end(), line.begin(), line.end() );
            }
        }

        return result;
    }

    void addLightning( World & world, const Actor & self, const std::vector<Pos> & tiles )
    {
        // Every line of the cross is a separate lightning.
        std::vector<Pos> line;
        for ( const Pos & pos : tiles ) {
            if ( line.empty() || getRange( pos, self.pos ) == 1 ) {
                if ( !line.empty() ) {
                    addEffect( world, EventType::LIGHTNING, self, line.back(), 0, Element::LIGHTNING, line );
                }
                line = { self.pos };
            }
            line.push_back( pos );
        }

        if ( !line.empty() ) {
            addEffect( world, EventType::LIGHTNING, self, line.back(), 0, Element::LIGHTNING, line );
        }
    }

    // Water conducts lightning: everybody who stands in the same pool is hit.
    void addWetTiles( const World & world, std::vector<Pos> & tiles )
    {
        constexpr size_t maxCount{ 60 };

        std::vector<Pos> pool;
        for ( const Pos & pos : tiles ) {
            if ( world.floor.at( pos ).type == TileType::WATER ) {
                pool.push_back( pos );
            }
        }

        for ( size_t i = 0; i < pool.size() && tiles.size() < maxCount; ++i ) {
            const Pos current = pool[i];
            for ( const Pos & direction : directions4 ) {
                const Pos next = current + direction;
                if ( world.floor.at( next ).type == TileType::WATER && !contains( tiles, next ) ) {
                    pool.push_back( next );
                    tiles.push_back( next );
                }
            }
        }
    }

    // The first 'lineCount' tiles are a cross, all others are wet.
    void addStorm( World & world, const Actor & self, const std::vector<Pos> & tiles, const int32_t lineCount )
    {
        const auto wet = tiles.begin() + std::min<ptrdiff_t>( std::max( lineCount, 0 ), static_cast<ptrdiff_t>( tiles.size() ) );

        addLightning( world, self, { tiles.begin(), wet } );
        if ( wet != tiles.end() ) {
            addEffect( world, EventType::EXPLOSION, self, *wet, 1, Element::LIGHTNING, { wet, tiles.end() } );
        }
    }

    void performAirElemental( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE && !intent.tiles.empty() ) {
            world.teleport( self, intent.tiles.back() );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            addStorm( world, self, intent.tiles, self.memory.x );
            swing( world, self, intent, 1, { Element::LIGHTNING, 0, Status::COUNT, 0 } );
        }
    }

    void planAirElemental( World & world, Actor & self, const Intent & previous )
    {
        constexpr int32_t length{ 5 };

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        std::vector<Pos> tiles = getCross( world, self.pos, length, false );
        self.memory.x = static_cast<int32_t>( tiles.size() );
        addWetTiles( world, tiles );
        if ( isAligned( world, self.pos, foe->pos, length, self ) && isFairShot( world, self, *foe, tiles ) ) {
            announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
            return;
        }

        if ( getRange( self.pos, foe->pos ) <= 8 ) {
            std::vector<Pos> places;
            for ( const Pos & pos : findPlaces( world, self, foe->pos, 2, 4, self.pos, 8 ) ) {
                if ( isAligned( world, pos, foe->pos, length, self ) ) {
                    places.push_back( pos );
                }
            }

            if ( !places.empty() ) {
                announce( self, IntentType::MOVE, { getRandomPlace( world, places ) } );
                // It cannot appear and strike all the time.
                self.timer = 1;
                return;
            }
        }

        planMelee( world, self, previous );
    }

    // Minotaur: becomes a whirlwind which follows the hero for several turns, then it is dizzy. The phase is the number of whirls, 'memory' is the next place.
    constexpr int32_t whirlCount{ 3 };

    void performMinotaur( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            if ( self.memory != self.pos ) {
                world.moveActor( self, self.memory, 1 );
            }

            swing( world, self, intent, 0 );
            self.timer = 0;

            if ( ++self.phase >= whirlCount && self.isAlive() ) {
                self.phase = 0;
                world.addFloatingText( self.pos, _( "Dizzy!" ) );
                // The current turn is also counted.
                world.addStatus( self, Status::STUN, 3 );
            }
        }
    }

    void planMinotaur( World & world, Actor & self, const Intent & /* previous */ )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            self.phase = 0;
            announceIdle( self );
            return;
        }

        if ( self.phase == 0 ) {
            if ( getDistance( self.pos, foe->pos ) > 1 ) {
                approach( world, self, foe->pos );
                return;
            }

            self.memory = self.pos;
            announceAttack( world, self, getRing( world, self.pos, 1 ), foe->pos, self.damage );
            return;
        }

        const Pos step = getDistance( self.pos, foe->pos ) > 1 ? findStep( world, self, foe->pos ) : Pos{};
        self.memory = self.pos + step;

        std::vector<Pos> tiles = getSquare( world, self.memory );
        tiles.erase( std::remove( tiles.begin(), tiles.end(), self.pos ), tiles.end() );

        if ( foe->id == heroId && !canHeroEscape( world, tiles, 1, &self ) ) {
            // There must be a way out, so it loses its balance earlier.
            self.phase = 0;
            self.timer = 2;
            announceIdle( self );
            return;
        }

        announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
    }

    // Medusa: her look goes along a line and turns to stone everyone who looks back.
    void performMedusa( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
            return;
        }

        if ( intent.type != IntentType::ATTACK || intent.tiles.empty() ) {
            return;
        }

        self.timer = 3;
        addEffect( world, EventType::ATTACK, self, intent.tiles.front(), 0, Element::POISON );

        for ( const Pos & pos : intent.tiles ) {
            Actor * target = world.getActorAt( pos );
            if ( target == nullptr || ( isFriend( self ) && isFriend( *target ) ) ) {
                continue;
            }

            if ( target->id == heroId ) {
                const Pos way = self.pos - target->pos;
                if ( way.x * target->facing.x + way.y * target->facing.y <= 0 ) {
                    world.addFloatingText( target->pos, _( "Looked away!" ) );
                    continue;
                }
            }
            else if ( !isFriend( *target ) && !isFriend( self ) ) {
                // Other monsters know her well.
                continue;
            }

            // The current turn is also counted.
            hitActor( world, self, *target, intent.damage, getDirection( self.pos, pos ), { Element::PHYSICAL, 0, Status::STUN, target->id == heroId ? 3 : 2 } );
        }
    }

    void planMedusa( World & world, Actor & self, const Intent & /* previous */ )
    {
        constexpr int32_t range{ 6 };

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( isAligned( world, self.pos, foe->pos, range, self ) ) {
            std::vector<Pos> tiles = getLine( world, self.pos, getDirection( self.pos, foe->pos ), range );

            // It must be always possible to turn away in time.
            if ( foe->id != heroId || canHeroEscape( world, tiles, 1, &self ) ) {
                announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
                return;
            }

            if ( getDistance( self.pos, foe->pos ) > 1 ) {
                approach( world, self, foe->pos );
            }
            else {
                announceIdle( self );
            }
            return;
        }

        approachLine( world, self, foe->pos, 2, range );
    }

    // Genie: appears next to the hero and takes half of his health.
    void performGenie( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 3 );
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 2 );
        }
    }

    void planGenie( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( getDistance( self.pos, foe->pos ) == 1 ) {
            announceAttack( world, self, { foe->pos }, foe->pos, std::clamp( foe->hp / 2, 1, 8 ) );
            return;
        }

        if ( getRange( self.pos, foe->pos ) <= 6 ) {
            std::vector<Pos> places;
            for ( const Pos & pos : findPlaces( world, self, foe->pos, 1, 1, self.pos, 6 ) ) {
                if ( getDistance( pos, foe->pos ) == 1 ) {
                    places.push_back( pos );
                }
            }

            if ( !places.empty() ) {
                turnTo( self, foe->pos );
                announce( self, IntentType::MOVE, { getRandomPlace( world, places ) } );
                return;
            }
        }

        planMelee( world, self, previous );
    }

    // Iron golem: repeats the steps of the hero at once, wherever they lead. It comes closer only when the hero stands still. 'memory' is the last place of the hero.
    void crushTile( World & world, Actor & self, const Pos & direction )
    {
        const Pos next = self.pos + direction;

        if ( world.floor.at( next ).type == TileType::CHASM && world.getActorAt( next ) == nullptr ) {
            // Nobody can push it, but it can fall on its own.
            Event event;
            event.type = EventType::MOVE;
            event.actorId = self.id;
            event.from = self.pos;
            event.to = next;
            world.addEvent( std::move( event ) );

            self.pos = next;
            world.addFloatingText( next, _( "Falls!" ) );

            Damage damage;
            damage.amount = 99;
            damage.sourceId = heroId;
            damage.depth = maxChainDepth;
            world.hurt( self, damage );
            return;
        }

        Actor * other = world.getActorAt( next );
        if ( other != nullptr && other->id != heroId ) {
            // It does not notice who is on the way.
            addEffect( world, EventType::ATTACK, self, next );
            hitActor( world, self, *other, self.damage, direction, { Element::PHYSICAL, 1, Status::COUNT, 0 } );
        }

        world.moveActor( self, next );
        self.facing = direction;
    }

    void performIronGolem( World & world, Actor & self, const Intent & intent )
    {
        Pos step = world.hero.pos - std::exchange( self.memory, world.hero.pos );
        if ( world.isRealTime && step != Pos{} ) {
            // The hero could have made several steps.
            step = getRange( {}, step ) > 4 ? Pos{} : getDirection( {}, step );
        }

        if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 1, { Element::PHYSICAL, 1, Status::COUNT, 0 } );
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
        }
        else if ( !isFriend( self ) && self.phase > 0 && getDistance( {}, step ) == 1 ) {
            crushTile( world, self, step );
        }
        else if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent );
            self.timer = 1;
        }
    }

    void planIronGolem( World & world, Actor & self, const Intent & /* previous */ )
    {
        self.phase = 1;
        self.memory = world.hero.pos;

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
        }
        else if ( getDistance( self.pos, foe->pos ) == 1 ) {
            announceAttack( world, self, getArc( world, self.pos, getDirection( self.pos, foe->pos ) ), foe->pos, self.damage );
        }
        else {
            approach( world, self, foe->pos );
        }
    }

    // Phoenix: flies through everybody along a line and sets it on fire. It rises from the ashes if nobody finishes it off. The phase is 1 for the ashes.
    constexpr int32_t ashesTurns{ 4 };

    void performPhoenix( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, 1 );
            return;
        }

        if ( intent.type != IntentType::ATTACK || intent.tiles.empty() ) {
            return;
        }

        Pos landing = self.pos;
        for ( const Pos & pos : intent.tiles ) {
            if ( world.isFree( pos, self ) && world.floor.at( pos ).type != TileType::CHASM ) {
                landing = pos;
            }
        }

        world.moveActor( self, landing, 1 );
        world.nextStep();
        const bool isHit = hitTiles( world, self, intent.tiles, intent.damage, { Element::FIRE, 0, Status::COUNT, 0 } );

        for ( const Pos & pos : intent.tiles ) {
            if ( pos != landing && pos != world.hero.pos ) {
                world.addFire( pos, 3 );
            }
        }

        self.timer = isHit ? 1 : 2;
    }

    void planPhoenix( World & world, Actor & self, const Intent & /* previous */ )
    {
        constexpr int32_t range{ 7 };

        if ( self.phase == 1 ) {
            // Nobody has finished it off in time.
            self.phase = 0;
            world.heal( self, self.maxHp );
            world.addFloatingText( self.pos, _( "Rises from the ashes!" ) );
            addEffect( world, EventType::EXPLOSION, self, self.pos, 1, Element::FIRE, { self.pos } );
            announceIdle( self );
            return;
        }

        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        if ( isAligned( world, self.pos, foe->pos, range, self ) ) {
            const Pos direction = getDirection( self.pos, foe->pos );
            std::vector<Pos> tiles = getLine( world, self.pos, direction, getDistance( self.pos, foe->pos ) + 3 );
            if ( isFairShot( world, self, *foe, tiles ) ) {
                announceAttack( world, self, std::move( tiles ), foe->pos, self.damage );
                return;
            }
        }

        approachLine( world, self, foe->pos, 1, range );
    }

    // Water elemental: every wound divides it into two. It puts out fire.
    void performWaterElemental( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            if ( walk( world, self, intent ) && world.floor.at( self.pos ).fire != eternalFire ) {
                world.floor.at( self.pos ).fire = 0;
            }
            self.phase = ( self.phase + 1 ) % 2;
            self.timer = self.phase == 0 ? 1 : 0;
        }
        else if ( intent.type == IntentType::ATTACK ) {
            swing( world, self, intent, 0 );
        }
    }

    void hurtWaterElemental( World & world, Actor & self, const Damage & /* damage */ )
    {
        const int32_t half = self.hp / 2;
        if ( half < 1 ) {
            return;
        }

        self.hp -= half;
        self.maxHp = self.hp;
        world.spawnEnemy( WATER_ELEMENTAL, self.pos, self.isAlly, half );
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Bosses

    // Bosses repeat a list of moves which gets longer and more dangerous when they lose health.
    enum class Move : uint8_t
    {
        // Comes closer if the hero is far away. This is the time to hit it.
        REST,

        // Three tiles in front.
        CLAW,
        // Everything around.
        SPIN,
        // The whole line. The boss flies over the hero and lands behind him.
        SWOOP,
        // The same line for those who cannot fly.
        BEAM,
        // The whole row and the whole column of the boss.
        CROSS,
        DIAGONALS,

        // Every second tile of the room like on a chessboard, then all the others.
        CHECKERS,
        CHECKERS_NEXT,
        // Every second row or column, then all the others.
        STRIPES,
        STRIPES_NEXT,

        // A wave that goes away from the boss.
        WAVE_1,
        WAVE_2,
        WAVE_3,

        // 3x3 tiles.
        BOULDER,

        // These moves are announced two turns before.
        BREATH_WARNING,
        BREATH,
        JUMP_WARNING,
        JUMP,

        // Three heads bite one after another. The heads are tangled if all of them have missed.
        BITE_1,
        BITE_2,
        BITE_3,
        // Lightning falls on random tiles and on the hero.
        RAIN,
        // Several tiles of the arena change forever, every boss has its own way to do it.
        BREAK,
        // Appears far away from the hero.
        BLINK,

        SUMMON,

        // Shots for the real time. In turns there is nothing to dodge, so these moves are skipped.
        FAN,
        RING,
        // A lot of shots one after another, their directions rotate.
        SPIRAL,

        // The moment of weakness: it cannot move and every blow is stronger.
        EXHAUST
    };

    struct Stage
    {
        // This stage begins when the health is not bigger than this value. In percents.
        int32_t health{ 100 };
        std::vector<Move> moves;
    };

    const std::vector<Stage> & getStages( const int32_t kind )
    {
        using M = Move;

        static const std::vector<Stage> boneDragon{
            { 100, { M::SWOOP, M::REST, M::FAN, M::REST, M::CHECKERS, M::CHECKERS_NEXT, M::REST, M::CLAW, M::REST, M::REST } },
            { 60,
              { M::BREAK, M::SUMMON, M::SWOOP, M::SWOOP, M::EXHAUST, M::REST, M::RING, M::FAN, M::REST, M::CHECKERS, M::CHECKERS_NEXT, M::CHECKERS_NEXT, M::REST, M::REST,
                M::SPIN, M::REST, M::REST } },
        };

        static const std::vector<Stage> lichLord{
            { 100, { M::BOULDER, M::BOULDER, M::REST, M::FAN, M::REST, M::CROSS, M::REST, M::BLINK, M::REST } },
            { 65, { M::SUMMON, M::BOULDER, M::REST,   M::RING,   M::REST, M::BOULDER, M::REST,    M::CROSS,   M::DIAGONALS, M::REST, M::BREAK, M::BLINK,
                    M::SPIRAL, M::SPIRAL,  M::SPIRAL, M::SPIRAL, M::REST, M::REST,    M::BOULDER, M::BOULDER, M::REST,      M::REST, M::BLINK, M::REST } },
        };

        static const std::vector<Stage> cyclops{
            { 100, { M::BEAM, M::REST, M::FAN, M::REST, M::REST, M::BOULDER, M::BOULDER, M::REST, M::REST, M::WAVE_1, M::WAVE_2, M::WAVE_3, M::REST, M::REST } },
            { 65,
              { M::SUMMON, M::BOULDER, M::BOULDER, M::REST, M::BREATH_WARNING, M::BREATH, M::REST, M::REST, M::RING, M::FAN, M::REST, M::WAVE_1, M::WAVE_2, M::WAVE_3,
                M::REST, M::REST } },
            { 30, { M::BREAK, M::CROSS,          M::DIAGONALS, M::CROSS, M::REST, M::REST,   M::RING,   M::RING,   M::REST,   M::BOULDER, M::BOULDER,
                    M::REST,  M::BREATH_WARNING, M::BREATH,    M::REST,  M::REST, M::WAVE_1, M::WAVE_2, M::WAVE_1, M::WAVE_2, M::REST,    M::REST } },
        };

        static const std::vector<Stage> hydra{
            { 100, { M::BITE_1, M::BITE_2, M::BITE_3, M::REST, M::REST, M::BOULDER, M::REST, M::FAN, M::REST } },
            { 65,
              { M::BREAK, M::BITE_1, M::BITE_2, M::BITE_3, M::REST, M::REST, M::FAN, M::FAN, M::REST, M::BOULDER, M::BOULDER, M::REST, M::WAVE_1, M::WAVE_2, M::REST,
                M::REST } },
            { 30, { M::BREAK,  M::STRIPES, M::STRIPES_NEXT, M::REST,   M::SPIRAL, M::SPIRAL, M::SPIRAL, M::SPIRAL, M::SPIRAL,  M::REST,    M::BITE_1, M::BITE_2,
                    M::BITE_3, M::REST,    M::REST,         M::WAVE_1, M::WAVE_2, M::WAVE_1, M::REST,   M::REST,   M::BOULDER, M::BOULDER, M::REST } },
        };

        static const std::vector<Stage> blackDragon{
            { 100,
              { M::BREATH_WARNING, M::BREATH, M::REST, M::REST, M::FAN, M::REST, M::STRIPES, M::STRIPES_NEXT, M::REST, M::REST, M::CLAW, M::REST, M::RING, M::REST,
                M::SWOOP, M::REST, M::REST } },
            { 65, { M::SUMMON, M::JUMP_WARNING, M::JUMP,         M::EXHAUST,      M::REST, M::BREATH_WARNING, M::BREATH, M::REST, M::FAN,  M::FAN,
                    M::REST,   M::STRIPES,      M::STRIPES_NEXT, M::STRIPES_NEXT, M::REST, M::REST,           M::SPIN,   M::RING, M::REST, M::REST } },
            { 30, { M::BREAK,         M::CROSS,         M::DIAGONALS, M::REST, M::SPIRAL,         M::SPIRAL, M::SPIRAL,  M::SPIRAL,
                    M::SPIRAL,        M::SPIRAL,        M::REST,      M::REST, M::JUMP_WARNING,   M::JUMP,   M::EXHAUST, M::CHECKERS,
                    M::CHECKERS_NEXT, M::CHECKERS_NEXT, M::REST,      M::REST, M::BREATH_WARNING, M::BREATH, M::REST,    M::REST } },
        };

        static const std::vector<Stage> titan{
            { 100, { M::RAIN, M::RAIN, M::REST, M::RING, M::REST, M::BEAM, M::BEAM, M::REST, M::FAN, M::REST, M::WAVE_1, M::WAVE_2, M::REST, M::REST } },
            { 65,
              { M::BREAK, M::CROSS, M::DIAGONALS, M::REST, M::RING, M::RING, M::REST, M::BREATH_WARNING, M::BREATH, M::EXHAUST, M::REST, M::SUMMON, M::RAIN, M::RAIN,
                M::REST, M::REST } },
            { 30, { M::BREAK, M::RAIN,      M::RAIN,  M::RAIN, M::REST,           M::SPIRAL, M::SPIRAL,  M::SPIRAL, M::SPIRAL, M::SPIRAL, M::SPIRAL, M::REST, M::REST,
                    M::CROSS, M::DIAGONALS, M::CROSS, M::REST, M::BREATH_WARNING, M::BREATH, M::EXHAUST, M::WAVE_1, M::WAVE_2, M::WAVE_3, M::REST,   M::REST } },
        };

        switch ( kind ) {
        case BONE_DRAGON:
            return boneDragon;
        case LICH_LORD:
            return lichLord;
        case CYCLOPS:
            return cyclops;
        case HYDRA:
            return hydra;
        case TITAN:
            return titan;
        default:
            break;
        }

        assert( kind == BLACK_DRAGON );
        return blackDragon;
    }

    // The state of a boss: 'phase' is the stage * 100 + the number of the next move, 'timer' is the announced move, 'memory' is the target of this move.
    constexpr int32_t stageSize{ 100 };
    constexpr int32_t maxBossRange{ 20 };
    // This value of 'memory' means that the boss has made a mistake and becomes helpless.
    constexpr Pos helplessMark{ -100, -100 };

    // Tiles of the room for which the condition is true.
    template <typename Condition>
    std::vector<Pos> selectRoomTiles( const World & world, const Actor & self, const Condition & condition )
    {
        Pos from{ self.pos.x - 6, self.pos.y - 6 };
        Pos to{ self.pos.x + 6, self.pos.y + 6 };

        int16_t roomId = world.floor.at( self.pos ).room;
        if ( roomId < 0 ) {
            roomId = world.floor.at( world.hero.pos ).room;
        }
        if ( roomId >= 0 && roomId < static_cast<int16_t>( world.floor.rooms.size() ) ) {
            const Room & room = world.floor.rooms[static_cast<size_t>( roomId )];
            from = { room.x, room.y };
            to = { room.x + room.width - 1, room.y + room.height - 1 };
        }

        std::vector<Pos> result;
        for ( int32_t y = from.y; y <= to.y; ++y ) {
            for ( int32_t x = from.x; x <= to.x; ++x ) {
                const Pos pos{ x, y };
                if ( !world.isOpaque( pos ) && condition( pos ) ) {
                    result.push_back( pos );
                }
            }
        }

        return result;
    }

    int32_t countMinions( const World & world )
    {
        return static_cast<int32_t>( std::count_if( world.enemies.begin(), world.enemies.end(), [&world]( const Actor & enemy ) {
            return enemy.isAlive() && !enemy.isBoss && World::isHostile( enemy ) && enemy.isAwake && getRange( enemy.pos, world.hero.pos ) <= 12;
        } ) );
    }

    Element getBossElement( const Actor & self, const Move move )
    {
        const bool isFar = ( move == Move::BEAM || move == Move::BREATH || move == Move::CROSS || move == Move::DIAGONALS || move == Move::RAIN );

        switch ( self.kind ) {
        case BLACK_DRAGON:
            return ( move == Move::CLAW || move == Move::SPIN || move == Move::SWOOP ) ? Element::PHYSICAL : Element::FIRE;
        case CYCLOPS:
        case TITAN:
            return isFar ? Element::LIGHTNING : Element::PHYSICAL;
        case LICH_LORD:
            return Element::POISON;
        case HYDRA:
            return ( move == Move::BOULDER || move == Move::STRIPES || move == Move::STRIPES_NEXT ) ? Element::POISON : Element::PHYSICAL;
        default:
            break;
        }

        return Element::PHYSICAL;
    }

    // It cannot do anything and every blow deals more damage.
    void exhaust( World & world, Actor & self, const int32_t turns, const char * reason )
    {
        world.addFloatingText( self.pos, reason );
        addEffect( world, EventType::SHAKE, self, self.pos, 2 );

        // The usual way does not work for bosses.
        self[Status::STUN] = static_cast<int16_t>( turns );
        world.addStatus( self, Status::MARK, turns + 1 );
        announceIdle( self );
    }

    void changeTile( World & world, const Actor & self, const Pos & pos, const TileType type )
    {
        Cell & cell = world.floor.at( pos );
        cell.type = type;
        cell.fire = 0;
        cell.poison = 0;
        if ( type == TileType::SPIKES ) {
            cell.variant = 1;
        }

        addEffect( world, EventType::WALL_BROKEN, self, pos );
    }

    bool isSurroundedByFloor( const World & world, const Pos & pos )
    {
        return std::all_of( directions8.begin(), directions8.end(), [&world, &pos]( const Pos & direction ) {
            const TileType type = world.floor.at( pos + direction ).type;
            return type == TileType::FLOOR || type == TileType::SPIKES;
        } );
    }

    // Tiles which can become holes and so on. They never touch each other or walls, so it is always possible to go around them.
    std::vector<Pos> getBreakTiles( World & world, const Actor & self )
    {
        constexpr size_t maxCount{ 7 };

        std::vector<Pos> places = selectRoomTiles( world, self, [&world, &self]( const Pos & pos ) {
            return world.floor.at( pos ).type == TileType::FLOOR && pos != self.pos && pos != world.floor.stairs && isSurroundedByFloor( world, pos );
        } );

        std::vector<Pos> result;
        while ( !places.empty() && result.size() < maxCount ) {
            const Pos next = getRandomPlace( world, places );
            result.push_back( next );
            places.erase( std::remove_if( places.begin(), places.end(), [&next]( const Pos & pos ) { return getRange( pos, next ) < 2; } ), places.end() );
        }

        return result;
    }

    void breakTiles( World & world, Actor & self, const std::vector<Pos> & tiles )
    {
        constexpr int32_t longTime{ 40 };

        for ( const Pos & pos : tiles ) {
            Actor * other = world.getActorAt( pos );
            if ( pos == world.hero.pos || ( other != nullptr ? other->isHeavy : !world.isFree( pos, world.hero ) ) || !isSurroundedByFloor( world, pos ) ) {
                continue;
            }

            switch ( self.kind ) {
            case BONE_DRAGON:
                // Bones stick out of the floor.
                changeTile( world, self, pos, TileType::SPIKES );
                break;
            case TITAN:
                if ( self.phase / stageSize < 2 ) {
                    // Water conducts his lightning.
                    changeTile( world, self, pos, TileType::WATER );
                    for ( const Pos & direction : directions4 ) {
                        if ( world.floor.at( pos + direction ).type == TileType::FLOOR && !isCrossing( world.floor, pos + direction ) ) {
                            changeTile( world, self, pos + direction, TileType::WATER );
                        }
                    }
                    break;
                }
                [[fallthrough]];
            case CYCLOPS:
                changeTile( world, self, pos, TileType::CHASM );
                if ( other != nullptr && !other->isFlying ) {
                    Damage damage;
                    damage.amount = 99;
                    damage.sourceId = heroId;
                    damage.depth = maxChainDepth;
                    world.hurt( *other, damage );
                }
                break;
            case BLACK_DRAGON:
                world.addFire( pos, longTime );
                break;
            default:
                for ( const Pos & near : getSquare( world, pos ) ) {
                    if ( getDistance( near, pos ) <= 1 && near != world.hero.pos ) {
                        world.addPoison( near, longTime / 2 );
                    }
                }
                break;
            }
        }
    }

    // The heavy stone stays where it has fallen. It is possible to hide behind it.
    void leaveStone( World & world, const Actor & self, const Pos & pos )
    {
        constexpr int32_t maxCount{ 5 };

        const Cell & cell = world.floor.at( pos );
        // Somebody could have appeared there in this turn.
        if ( !world.isFree( pos, world.hero ) || cell.type != TileType::FLOOR || pos == world.floor.stairs || !isSurroundedByFloor( world, pos )
             || std::any_of( world.floor.pickups.begin(), world.floor.pickups.end(), [&pos]( const Pickup & pickup ) { return pickup.pos == pos; } ) ) {
            return;
        }

        const int16_t room = cell.room;
        if ( std::count_if( world.floor.cells.begin(), world.floor.cells.end(),
                            [room]( const Cell & other ) { return other.type == TileType::CRACKED_WALL && other.room == room; } )
             < maxCount ) {
            changeTile( world, self, pos, TileType::CRACKED_WALL );
        }
    }

    void performBoss( World & world, Actor & self, const Intent & intent )
    {
        if ( intent.type == IntentType::MOVE ) {
            walk( world, self, intent, self.kind == LICH_LORD ? 3 : ( self.isFlying ? 1 : 0 ) );
            return;
        }

        const Move move = static_cast<Move>( self.timer );

        if ( intent.type == IntentType::SPECIAL && move == Move::SUMMON ) {
            // Every boss has its own servants: bones protect the lich, bombs of halflings hurt the cyclops as well, elementals spread fire and lightning.
            const int32_t kind = [&self]() {
                switch ( self.kind ) {
                case LICH_LORD:
                    return BONES;
                case CYCLOPS:
                    return HALFLING;
                case BLACK_DRAGON:
                    return FIRE_ELEMENTAL;
                case TITAN:
                    return AIR_ELEMENTAL;
                default:
                    return SKELETON;
                }
            }();
            for ( const Pos & pos : intent.tiles ) {
                world.spawnEnemy( kind, pos );
            }
            return;
        }

        if ( intent.type != IntentType::ATTACK || intent.tiles.empty() ) {
            return;
        }

        const Blow blow{ getBossElement( self, move ), 0, Status::COUNT, 0 };

        switch ( move ) {
        case Move::CLAW:
        case Move::SPIN:
            addEffect( world, EventType::ATTACK, self, intent.tiles.front() );
            break;
        case Move::SWOOP: {
            Pos landing = self.pos;
            for ( const Pos & pos : intent.tiles ) {
                if ( world.isFree( pos, self ) && world.floor.at( pos ).type != TileType::CHASM ) {
                    landing = pos;
                }
            }
            world.moveActor( self, landing, 1 );
            break;
        }
        case Move::JUMP: {
            Pos landing = self.pos;
            int32_t bestDistance = std::numeric_limits<int32_t>::max();
            for ( const Pos & pos : intent.tiles ) {
                const int32_t distance = getDistance( self.memory, pos );
                if ( distance < bestDistance && world.isFree( pos, self ) && world.floor.at( pos ).type != TileType::CHASM ) {
                    landing = pos;
                    bestDistance = distance;
                }
            }
            world.moveActor( self, landing, 1 );
            world.nextStep();
            addEffect( world, EventType::EXPLOSION, self, self.memory, 1, blow.element, intent.tiles );
            addEffect( world, EventType::SHAKE, self, self.pos, 3 );
            break;
        }
        case Move::BEAM:
        case Move::CROSS:
        case Move::DIAGONALS:
        case Move::BREATH:
            addEffect( world, EventType::ATTACK, self, intent.tiles.front(), 0, blow.element );
            if ( blow.element == Element::LIGHTNING && move != Move::BREATH ) {
                const std::vector<Pos> cross = getCross( world, self.pos, maxBossRange, move == Move::DIAGONALS );
                const auto isDry = [&cross]( const Pos & pos ) { return contains( cross, pos ); };
                addStorm( world, self, intent.tiles, static_cast<int32_t>( std::count_if( intent.tiles.begin(), intent.tiles.end(), isDry ) ) );
            }
            else {
                addEffect( world, EventType::EXPLOSION, self, self.pos, 2, blow.element, intent.tiles );
            }
            addEffect( world, EventType::SHAKE, self, self.pos, 2 );
            break;
        case Move::BOULDER:
            addEffect( world, EventType::ATTACK, self, self.memory );
            addEffect( world, EventType::PROJECTILE, self, self.memory, static_cast<int32_t>( self.kind == CYCLOPS ? Projectile::ROCK : Projectile::MAGIC ),
                       blow.element );
            world.nextStep();
            addEffect( world, EventType::EXPLOSION, self, self.memory, 1, blow.element, intent.tiles );
            addEffect( world, EventType::SHAKE, self, self.memory, 1 );
            break;
        case Move::RAIN:
            addEffect( world, EventType::ATTACK, self, world.hero.pos, 0, blow.element );
            for ( const Pos & pos : intent.tiles ) {
                addEffect( world, EventType::LIGHTNING, self, pos, 0, blow.element, { pos + Pos{ 0, -4 }, pos } );
            }
            break;
        case Move::BITE_1:
        case Move::BITE_2:
        case Move::BITE_3:
            addEffect( world, EventType::ATTACK, self, intent.tiles.front() );
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
            break;
        default:
            addEffect( world, EventType::ATTACK, self, world.hero.pos, 0, blow.element );
            addEffect( world, EventType::EXPLOSION, self, self.pos, 1, blow.element, intent.tiles );
            addEffect( world, EventType::SHAKE, self, self.pos, 1 );
            break;
        }

        const bool isHit = hitTiles( world, self, intent.tiles, intent.damage, blow );
        if ( !self.isAlive() || world.state != RunState::PLAYING ) {
            return;
        }

        if ( move == Move::BREAK ) {
            breakTiles( world, self, intent.tiles );
        }
        else if ( move == Move::BOULDER ) {
            if ( self.kind == CYCLOPS ) {
                leaveStone( world, self, self.memory );
            }
            else {
                // Do not touch it for a while.
                for ( const Pos & pos : intent.tiles ) {
                    if ( pos != world.hero.pos ) {
                        world.addPoison( pos, 4 );
                    }
                }
            }
        }
        else if ( self.kind == HYDRA && ( move == Move::BITE_1 || move == Move::BITE_2 || move == Move::BITE_3 ) ) {
            // 'memory.x' is the number of heads which have missed.
            self.memory.x = ( move == Move::BITE_1 ? 0 : self.memory.x ) + ( isHit ? 0 : 1 );
            if ( move == Move::BITE_3 && self.memory.x == 3 ) {
                self.memory = helplessMark;
            }
        }
        else if ( self.kind == CYCLOPS && ( move == Move::BEAM || move == Move::BREATH ) ) {
            // The ray breaks stones, but a big ray also comes back and blinds the one who has sent it.
            const Pos direction = getDirection( self.pos, intent.tiles.front() );
            const std::vector<Pos> line = getLine( world, self.pos, direction, maxBossRange );
            const Pos end = self.pos + direction * ( static_cast<int32_t>( line.size() ) + 1 );
            const Cell & cell = world.floor.at( end );

            if ( cell.type == TileType::CRACKED_WALL && cell.room == world.floor.at( self.pos ).room && cell.room >= 0 ) {
                changeTile( world, self, end, TileType::FLOOR );
                if ( move == Move::BREATH ) {
                    self.memory = helplessMark;
                }
            }
        }

        if ( self.kind == BLACK_DRAGON && ( move == Move::BREATH || move == Move::CROSS ) ) {
            // A part of the floor keeps burning, but there is always a way between the flames.
            for ( const Pos & pos : intent.tiles ) {
                if ( pos != world.hero.pos && pos.x % 2 == 0 && pos.y % 2 == 0 ) {
                    world.addFire( pos, self.phase / stageSize > 0 ? 8 : 4 );
                }
            }
        }
    }

    // Bosses shoot slowly but a lot. 'memory.x' is the angle of the spiral.
    void shootAsBoss( World & world, Actor & self )
    {
        const Move move = static_cast<Move>( self.timer );
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            return;
        }

        Shot shot = makeShot( self, Projectile::BONE );
        int32_t speed = 200;
        switch ( self.kind ) {
        case LICH_LORD:
        case HYDRA:
            shot.kind = Projectile::MAGIC;
            shot.element = Element::POISON;
            break;
        case CYCLOPS:
            shot.kind = Projectile::ROCK;
            shot.radius = 80;
            break;
        case BLACK_DRAGON:
            shot.kind = Projectile::FIREBALL;
            shot.element = Element::FIRE;
            speed = 215;
            break;
        case TITAN:
            shot.kind = Projectile::LIGHTNING;
            shot.element = Element::LIGHTNING;
            speed = 215;
            break;
        default:
            break;
        }

        const bool isAngry = self.phase >= 100;
        addEffect( world, EventType::ATTACK, self, foe->pos, 0, shot.element );

        switch ( move ) {
        case Move::FAN:
            shootFan( world, shot, aim( world, self, *foe, speed, 30 ), speed, isAngry ? 5 : 3, 2 );
            break;
        case Move::RING:
            shootRing( world, shot, speed * 9 / 10, world.depth > 2 ? 12 : 8, world.random( 0, 2 ) );
            break;
        case Move::SPIRAL:
            shootRing( world, shot, speed * 9 / 10, world.depth > 4 ? 6 : 4, self.memory.x );
            self.memory.x += 1;
            break;
        default:
            break;
        }
    }

    // Fills tiles and damage of the attack. Returns false if this move is not possible now.
    bool prepareMove( World & world, Actor & self, const Actor & foe, const Move move, std::vector<Pos> & tiles, int32_t & damage )
    {
        const Pos direction = getDirection( self.pos, foe.pos );
        const Pos side{ direction.y, direction.x };
        const bool isAlignedWithFoe = self.pos.x == foe.pos.x || self.pos.y == foe.pos.y;

        damage = self.damage;

        switch ( move ) {
        case Move::CLAW:
            if ( getDistance( self.pos, foe.pos ) != 1 ) {
                return false;
            }
            tiles = getArc( world, self.pos, direction );
            return true;
        case Move::SPIN:
            if ( getRange( self.pos, foe.pos ) != 1 ) {
                return false;
            }
            tiles = getRing( world, self.pos, 1 );
            return true;
        case Move::SWOOP:
            if ( !isAlignedWithFoe || !world.hasLineOfSight( self.pos, foe.pos ) ) {
                return false;
            }
            // It lands close enough for a counterattack.
            tiles = getLine( world, self.pos, direction, getDistance( self.pos, foe.pos ) + 2 );
            return true;
        case Move::BEAM:
            if ( !isAlignedWithFoe || !world.hasLineOfSight( self.pos, foe.pos ) ) {
                return false;
            }
            tiles = getLine( world, self.pos, direction, maxBossRange );
            ++damage;
            return true;
        case Move::CROSS:
        case Move::DIAGONALS:
            tiles = getCross( world, self.pos, maxBossRange, move == Move::DIAGONALS );
            return true;
        case Move::CHECKERS:
        case Move::CHECKERS_NEXT:
            self.memory.x = move == Move::CHECKERS ? ( foe.pos.x + foe.pos.y ) % 2 : 1 - self.memory.x;
            tiles = selectRoomTiles( world, self, [&self]( const Pos & pos ) { return ( pos.x + pos.y ) % 2 == self.memory.x; } );
            return true;
        case Move::STRIPES:
        case Move::STRIPES_NEXT:
            if ( move == Move::STRIPES ) {
                self.memory.y = world.random( 0, 1 );
                self.memory.x = ( self.memory.y == 0 ? foe.pos.x : foe.pos.y ) % 2;
            }
            else {
                self.memory.x = 1 - self.memory.x;
            }
            tiles = selectRoomTiles( world, self, [&self]( const Pos & pos ) { return ( self.memory.y == 0 ? pos.x : pos.y ) % 2 == self.memory.x; } );
            return true;
        case Move::WAVE_1:
        case Move::WAVE_2:
        case Move::WAVE_3:
            if ( move == Move::WAVE_1 && getRange( self.pos, foe.pos ) > 2 ) {
                return false;
            }
            tiles = getRing( world, self.pos, 1 + static_cast<int32_t>( move ) - static_cast<int32_t>( Move::WAVE_1 ) );
            return true;
        case Move::BOULDER:
            if ( !findAreaCenter( world, self, foe.pos, 1, self.memory ) ) {
                return false;
            }
            tiles = getSquare( world, self.memory );
            return true;
        case Move::BREATH_WARNING:
            self.memory = direction;
            tiles = getBreath( world, self.pos, self.memory, maxBossRange );
            ++damage;
            return true;
        case Move::BREATH:
            if ( getDistance( {}, self.memory ) != 1 ) {
                return false;
            }
            tiles = getBreath( world, self.pos, self.memory, maxBossRange );
            ++damage;
            return true;
        case Move::JUMP_WARNING:
            self.memory = foe.pos;
            tiles = getSquare( world, self.memory );
            ++damage;
            return true;
        case Move::BITE_1:
        case Move::BITE_2:
        case Move::BITE_3:
            // Its necks are long.
            if ( getRange( self.pos, foe.pos ) > 2 ) {
                return false;
            }
            for ( const Pos & pos : { foe.pos, foe.pos + side, foe.pos - side } ) {
                if ( !world.isOpaque( pos ) && pos != self.pos ) {
                    tiles.push_back( pos );
                }
            }
            return true;
        case Move::RAIN: {
            constexpr size_t count{ 14 };

            tiles.push_back( foe.pos );
            std::vector<Pos> places = selectRoomTiles( world, self, [&world, &self, &foe]( const Pos & pos ) {
                return pos != foe.pos && getRange( pos, foe.pos ) <= 4 && pos != self.pos && world.floor.at( pos ).type != TileType::CHASM;
            } );
            Rand::ShuffleWithGen( places, world.generator() );
            for ( const Pos & pos : places ) {
                if ( tiles.size() < count ) {
                    tiles.push_back( pos );
                }
            }
            return true;
        }
        case Move::BREAK:
            tiles = getBreakTiles( world, self );
            return true;
        case Move::FAN:
        case Move::RING:
        case Move::SPIRAL:
            if ( !world.isRealTime || !canShoot( world, self, foe, maxBossRange ) ) {
                return false;
            }
            tiles = { foe.pos };
            return true;
        case Move::JUMP:
            if ( !world.floor.isInside( self.memory ) ) {
                return false;
            }
            tiles = getSquare( world, self.memory );
            ++damage;
            return true;
        default:
            return false;
        }
    }

    void planBoss( World & world, Actor & self, const Intent & previous )
    {
        const Actor * foe = findFoe( world, self );
        if ( foe == nullptr ) {
            announceIdle( self );
            return;
        }

        const std::vector<Stage> & stages = getStages( self.kind );

        // It never becomes calm again, even if it was healed.
        int32_t stage = self.phase / stageSize;
        while ( stage + 1 < static_cast<int32_t>( stages.size() ) && self.hp * 100 <= stages[static_cast<size_t>( stage ) + 1].health * self.maxHp ) {
            ++stage;
            self.phase = stage * stageSize;

            addEffect( world, EventType::SHAKE, self, self.pos, 3 );
            world.addFloatingText( self.pos, _( "Rage!" ) );
        }

        const std::vector<Move> & moves = stages[static_cast<size_t>( stage )].moves;
        const bool isWarned = previous.type == IntentType::SPECIAL && !previous.tiles.empty();

        if ( self.memory == helplessMark ) {
            self.memory = {};
            exhaust( world, self, 3, self.kind == HYDRA ? _( "Tangled!" ) : _( "Blinded!" ) );
            return;
        }

        // Moves which are not possible now are skipped.
        for ( size_t attempt = 0; attempt < moves.size(); ++attempt ) {
            const int32_t index = self.phase % stageSize;
            const Move move = moves[static_cast<size_t>( index ) % moves.size()];

            const auto finish = [&self, &moves, index, stage, move]() {
                self.phase = stage * stageSize + ( index + 1 ) % static_cast<int32_t>( moves.size() );
                self.timer = static_cast<int32_t>( move );
            };

            if ( move == Move::REST ) {
                finish();
                if ( getRange( self.pos, foe->pos ) > ( self.kind == LICH_LORD ? 6 : 2 ) ) {
                    approach( world, self, foe->pos );
                }
                else {
                    announceIdle( self );
                    turnTo( self, foe->pos );
                }
                return;
            }

            if ( move == Move::EXHAUST ) {
                finish();
                if ( previous.type != IntentType::ATTACK ) {
                    // The big attack was not possible, so there is no reason to be tired.
                    continue;
                }

                exhaust( world, self, 3, _( "Exhausted!" ) );
                return;
            }

            if ( move == Move::BLINK ) {
                finish();
                const std::vector<Pos> places = findPlaces( world, self, foe->pos, 3, 5, self.pos, maxBossRange );
                if ( places.empty() ) {
                    continue;
                }

                turnTo( self, foe->pos );
                announce( self, IntentType::MOVE, { getRandomPlace( world, places ) } );
                return;
            }

            if ( move == Move::SUMMON ) {
                finish();
                if ( countMinions( world ) >= 2 ) {
                    continue;
                }

                std::vector<Pos> places = findPlaces( world, self, self.pos, 1, 3, self.pos, 3 );
                places.erase( std::remove_if( places.begin(), places.end(), [&foe]( const Pos & pos ) { return getRange( pos, foe->pos ) < 2; } ), places.end() );
                if ( places.size() < 2 ) {
                    continue;
                }

                Rand::ShuffleWithGen( places, world.generator() );
                places.resize( std::min<size_t>( places.size(), self.kind == LICH_LORD ? 3 : 2 ) );
                announce( self, IntentType::SPECIAL, std::move( places ) );
                return;
            }

            const bool isWarning = ( move == Move::BREATH_WARNING || move == Move::JUMP_WARNING );
            const bool isAfterWarning = ( move == Move::BREATH || move == Move::JUMP );

            std::vector<Pos> tiles;
            int32_t damage = 0;

            if ( ( isAfterWarning && !isWarned ) || !prepareMove( world, self, *foe, move, tiles, damage ) || tiles.empty() ) {
                // Some attacks need a better position. The boss does not try it forever.
                const bool isPositionNeeded
                    = ( move == Move::BITE_1 || move == Move::CLAW || move == Move::SPIN || move == Move::SWOOP || move == Move::BEAM || move == Move::WAVE_1 );
                if ( isPositionNeeded && world.chance( 80 ) ) {
                    if ( move == Move::SWOOP || move == Move::BEAM ) {
                        approachLine( world, self, foe->pos, 2, 20 );
                    }
                    else {
                        approach( world, self, foe->pos );
                    }

                    if ( self.intent.type == IntentType::MOVE ) {
                        return;
                    }
                }

                finish();
                continue;
            }

            finish();

            if ( move == Move::FAN || move == Move::RING || move == Move::SPIRAL ) {
                announceShot( self, foe->pos );
                return;
            }

            if ( self.kind == TITAN && getBossElement( self, move ) == Element::LIGHTNING ) {
                addWetTiles( world, tiles );
            }

            // It was possible to run away for two turns already.
            if ( !isAfterWarning && !canHeroEscape( world, tiles, isWarning ? 2 : 1, &self ) ) {
                continue;
            }

            announceAttack( world, self, std::move( tiles ), foe->pos, damage );
            if ( isWarning ) {
                self.intent.type = IntentType::SPECIAL;
            }
            return;
        }

        announceIdle( self );
    }

    // The Lich Lord is safe while his servants are alive.
    bool isProtectedByBones( const World & world, const Actor & self )
    {
        return self.kind == LICH_LORD && std::any_of( world.enemies.begin(), world.enemies.end(), []( const Actor & other ) {
                   return other.isAlive() && other.kind == BONES && World::isHostile( other );
               } );
    }

    void dieAsBones( World & world, const Actor & /* self */ )
    {
        for ( Actor & other : world.enemies ) {
            if ( other.isAlive() && other.isAwake && other.kind == LICH_LORD && !isProtectedByBones( world, other ) ) {
                exhaust( world, other, 4, _( "The shield is broken!" ) );
            }
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Elite

    constexpr int32_t guardRange{ 4 };

    // Everyone around the guardian gets a shield which stops one blow. It is renewed while the guardian is alive.
    void raiseShields( World & world, Actor & self )
    {
        constexpr int32_t period{ 5 };

        if ( self.trait != Trait::GUARDIAN || ( world.run.turns + self.id ) % period != 0 ) {
            return;
        }

        for ( Actor & other : world.enemies ) {
            if ( other.isAlive() && other.id != self.id && !other.isBoss && isFriend( other ) == isFriend( self ) && getRange( self.pos, other.pos ) <= guardRange ) {
                other.guard = 1;
            }
        }
    }

    // Swift creatures make two steps at once. The second step is never into danger.
    void addSecondStep( World & world, Actor & self )
    {
        const Actor * foe = findFoe( world, self );
        if ( self.trait != Trait::SWIFT || foe == nullptr || self.intent.type != IntentType::MOVE || self.intent.tiles.size() != 1 ) {
            return;
        }

        const Pos first = self.intent.tiles.front();
        for ( const Pos & direction : directions4 ) {
            const Pos second = first + direction;
            if ( getDistance( self.pos, first ) == 1 && getDistance( second, foe->pos ) < getDistance( first, foe->pos ) && isGoodPlace( world, second, self ) ) {
                self.intent.tiles.push_back( second );
                break;
            }
        }
    }

    void wound( World & world, Actor & self, const Damage & damage )
    {
        const Pattern & pattern = getPattern( self.kind );
        if ( pattern.hurt != nullptr ) {
            pattern.hurt( world, self, damage );
        }

        if ( self.trait != Trait::BLINKING || isUnable( self ) || damage.sourceId == 0 ) {
            return;
        }

        const std::vector<Pos> places = findPlaces( world, self, self.pos, 2, 3, self.pos, 3 );
        if ( !places.empty() ) {
            world.teleport( self, getRandomPlace( world, places ) );
            announceIdle( self );
        }
    }

    void die( World & world, const Actor & self )
    {
        const Pattern & pattern = getPattern( self.kind );
        if ( pattern.die != nullptr ) {
            pattern.die( world, self );
        }

        switch ( self.trait ) {
        case Trait::EXPLOSIVE:
            // The current turn is also counted, so there are two turns to run away.
            world.bombs.push_back( { self.pos, 3, 1, 4 + world.depth } );
            break;
        case Trait::SPLITTING:
            for ( int32_t i = 0; i < 2; ++i ) {
                world.spawnEnemy( self.kind, self.pos, self.isAlly, std::max( 1, self.maxHp / 3 ) );
            }
            break;
        case Trait::GUARDIAN:
            for ( Actor & other : world.enemies ) {
                other.guard = 0;
            }
            break;
        default:
            break;
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ All together

    // The time between the announcement of a move of a boss and the move itself. An angry boss is faster.
    int32_t getBossWindup( const World & world, const Actor & self )
    {
        const Move move = static_cast<Move>( self.timer );
        if ( self.intent.type != IntentType::ATTACK && self.intent.type != IntentType::SPECIAL && self.intent.type != IntentType::AIM ) {
            return 480;
        }

        if ( move == Move::SPIRAL && self.phase % stageSize > 1 ) {
            // Only the first of them is announced, there is enough time while the others are flying.
            const std::vector<Move> & moves = getStages( self.kind )[static_cast<size_t>( self.phase / stageSize )].moves;
            const size_t previous = static_cast<size_t>( self.phase % stageSize + static_cast<int32_t>( moves.size() ) - 2 ) % moves.size();
            if ( moves[previous] == Move::SPIRAL ) {
                return 260;
            }
        }

        return std::max( 860 - world.depth * 25 - self.phase / stageSize * 70, 600 );
    }

    // Enemies do not wait for the hero in the real time. A step is made at once and takes some time, so the visible body is always in time for the next decision.
    // An attack is announced after the step is over.
    void actInRealTime( World & world, Actor & self )
    {
        const Pattern & pattern = getPattern( self.kind );
        const Pace & pace = pattern.pace;
        const Intent intent = std::exchange( self.intent, {} );
        const Pos from = self.pos;
        const bool isSwift = self.trait == Trait::SWIFT;

        const auto wait = [&world, &self, isSwift]( const int32_t time ) {
            self.delay = world.getTicks( isSwift ? time * 2 / 3 : time );
            self.delayLength = self.delay;
        };

        if ( self.has( Status::FEAR ) && !isFriend( self ) ) {
            const Pos step = world.getStepAway( self, world.hero.pos );
            if ( step != Pos{} ) {
                world.moveActor( self, self.pos + step );
            }
            announceIdle( self );
            wait( pace.step );
            self.stepLength = self.delay;
            return;
        }

        if ( intent.type == IntentType::AIM ) {
            if ( pattern.shoot != nullptr ) {
                if ( !self.isBoss && !intent.tiles.empty() ) {
                    addEffect( world, EventType::ATTACK, self, intent.tiles.front() );
                }
                pattern.shoot( world, self );
            }
        }
        else if ( intent.type != IntentType::NONE && intent.type != IntentType::MOVE ) {
            pattern.perform( world, self, intent );
        }

        raiseShields( world, self );

        if ( !self.isAlive() || world.state != RunState::PLAYING ) {
            return;
        }

        if ( isUnable( self ) ) {
            announceIdle( self );
            self.delay = 1;
            return;
        }

        if ( self.pos != from && intent.type == IntentType::IDLE ) {
            // It was not an attack, so somebody follows the steps of the hero.
            announceIdle( self );
            wait( pace.step );
            self.stepLength = self.delay;
            return;
        }

        const bool isAfterAttack = intent.type == IntentType::ATTACK || intent.type == IntentType::SPECIAL || intent.type == IntentType::AIM;
        if ( !self.isBoss && ( self.timer > 0 || isAfterAttack ) ) {
            // The hero is much stronger on the last floors, so there is less time for a counterattack.
            const int32_t turns = std::exchange( self.timer, 0 );
            announceIdle( self );
            wait( 160 + turns * pace.rest * ( world.depth > 4 ? 3 : 4 ) / 4 );
            return;
        }

        if ( isFriend( self ) && findFoe( world, self ) == nullptr ) {
            // Follows the hero.
            if ( getDistance( self.pos, world.hero.pos ) > 2 ) {
                approach( world, self, world.hero.pos );
            }
            else {
                announceIdle( self );
            }
        }
        else if ( pattern.fight != nullptr ) {
            pattern.fight( world, self, intent );
        }
        else {
            pattern.plan( world, self, intent );
        }

        if ( self.intent.type == IntentType::MOVE ) {
            const Intent move = std::exchange( self.intent, {} );
            pattern.perform( world, self, move );
            if ( !self.isAlive() ) {
                return;
            }

            announceIdle( self );
            if ( !self.isBoss ) {
                self.timer = 0;
            }
            if ( self.trait == Trait::FIERY && self.pos != from ) {
                world.addFire( from, 3 );
            }
            wait( pace.step );
            self.stepLength = self.delay;
            return;
        }

        keepFair( world, self );

        if ( self.isBoss ) {
            self.delay = world.getTicks( getBossWindup( world, self ) );
            self.delayLength = self.delay;
        }
        else if ( self.intent.type == IntentType::IDLE || self.intent.type == IntentType::NONE ) {
            wait( 200 );
        }
        else {
            // Nobody winds up faster than the player can see it.
            self.delay = world.getTicks( std::max( pace.windup, shortestWindup ) );
            self.delayLength = self.delay;
        }
    }

    void act( World & world, Actor & self )
    {
        if ( self.trait != Trait::NONE && !self.isIntroduced ) {
            self.isIntroduced = true;
            world.addFloatingText( self.pos, _( getTraitName( self.trait ) ) );
        }

        if ( world.isRealTime ) {
            actInRealTime( world, self );
            return;
        }

        const Pattern & pattern = getPattern( self.kind );
        const Intent intent = std::exchange( self.intent, {} );
        const Pos from = self.pos;

        if ( self.has( Status::FEAR ) && !isFriend( self ) ) {
            flee( world, self, world.hero.pos );
            return;
        }

        if ( intent.type != IntentType::NONE ) {
            pattern.perform( world, self, intent );
        }

        if ( self.trait == Trait::FIERY && self.pos != from ) {
            world.addFire( from, 3 );
        }
        else if ( self.trait == Trait::SWIFT && self.timer > 0 ) {
            --self.timer;
        }

        if ( intent.type == IntentType::MOVE && self.timer == 1 && world.depth > 2 && self.isAlive() ) {
            // Below the crypt nobody takes a break in front of an enemy, and only the heaviest ones rest after a step on the last floors.
            const Actor * foe = findFoe( world, self );
            if ( ( world.depth > 4 && pattern.role != Role::TANK ) || ( foe != nullptr && getDistance( self.pos, foe->pos ) == 1 ) ) {
                self.timer = 0;
            }
        }

        if ( intent.type == IntentType::ATTACK && self.timer > 1 && world.depth > 4 && !self.isBoss && pattern.role != Role::TANK ) {
            // The hero is much stronger there, so there is less time for a counterattack.
            --self.timer;
        }

        raiseShields( world, self );

        if ( !self.isAlive() || world.state != RunState::PLAYING ) {
            return;
        }

        if ( isUnable( self ) || ( self.timer > 0 && !self.isBoss ) ) {
            self.timer = std::max( 0, self.timer - 1 );
            announceIdle( self );
            keepFair( world, self );
            return;
        }

        if ( isFriend( self ) && findFoe( world, self ) == nullptr ) {
            // Follows the hero.
            if ( getDistance( self.pos, world.hero.pos ) > 2 ) {
                approach( world, self, world.hero.pos );
            }
            else {
                announceIdle( self );
            }
            return;
        }

        pattern.plan( world, self, intent );
        addSecondStep( world, self );
        keepFair( world, self );
    }

    struct Entry
    {
        EnemyInfo info;
        Pattern pattern;
    };

    EnemyInfo makeInfo( const int32_t monsterId, const char * name, const char * description, const Theme theme, const int32_t cost, const int32_t hp,
                        const int32_t damage, const int32_t gold )
    {
        EnemyInfo info;
        info.monsterId = monsterId;
        info.name = name;
        info.description = description;
        info.theme = theme;
        info.cost = cost;
        info.hp = hp;
        info.damage = damage;
        info.gold = gold;
        info.act = act;
        info.onHurt = wound;
        info.onDeath = die;

        return info;
    }

    std::vector<Entry> makeEntries()
    {
        std::vector<Entry> entries( KIND_COUNT );

        // Crypt.
        entries[SKELETON]
            = { makeInfo( Monster::SKELETON, gettext_noop( "Skeleton" ), gettext_noop( "Acts every second turn. Hit it while it rests." ), Theme::CRYPT, 2, 2, 1, 2 ),
                { performSkeleton, planMelee, Role::WEAK, 1 } };

        entries[ZOMBIE] = { makeInfo( Monster::ZOMBIE, gettext_noop( "Zombie" ), gettext_noop( "Strong but clumsy: turning around takes a turn. Attack from the side." ),
                                      Theme::CRYPT, 3, 4, 2, 3 ),
                            { performZombie, planZombie, Role::TANK, 1 } };

        entries[PLAGUE_ZOMBIE] = { makeInfo( Monster::MUTANT_ZOMBIE, gettext_noop( "Plague Zombie" ),
                                             gettext_noop( "Bursts into a poisonous cloud. Step back after the kill." ), Theme::CRYPT, 2, 2, 1, 2 ),
                                   { performPlagueZombie, planMelee, Role::WEAK, 1 } };
        entries[PLAGUE_ZOMBIE].pattern.die = dieAsPlagueZombie;

        entries[GHOST] = { makeInfo( Monster::GHOST, gettext_noop( "Ghost" ),
                                     gettext_noop( "Goes through walls and eats your light. It does not dare to move while you look at it." ), Theme::CRYPT, 3, 2, 1, 3 ),
                           { performGhost, planGhost, Role::HUNTER, 1 } };
        entries[GHOST].info.isFlying = true;
        entries[GHOST].info.isGhost = true;

        entries[VAMPIRE] = { makeInfo( Monster::VAMPIRE, gettext_noop( "Vampire" ),
                                       gettext_noop( "Bites, heals itself and flies away. If it misses, it is helpless for a while." ), Theme::CRYPT, 4, 3, 1, 5 ),
                             { performVampire, planVampire, Role::HUNTER, 2 } };
        entries[VAMPIRE].info.isFlying = true;

        entries[MUMMY] = { makeInfo( Monster::MUMMY, gettext_noop( "Mummy" ),
                                     gettext_noop( "Throws its bandages three tiles ahead and pulls you close. Its curse makes every blow more painful." ), Theme::CRYPT,
                                     4, 5, 1, 4 ),
                           { performMummy, planMummy, Role::TANK, 2 } };

        entries[LICH] = { makeInfo( Monster::LICH, gettext_noop( "Lich" ), gettext_noop( "Throws clouds of death from afar and then rests for two turns. Get close." ),
                                    Theme::CRYPT, 4, 3, 1, 5 ),
                          { performLich, planLich, Role::SHOOTER, 1 } };

        entries[DWARF] = { makeInfo( Monster::DWARF, gettext_noop( "Dwarf" ), gettext_noop( "Its shield stops every blow from the front. It is open after a swing." ),
                                     Theme::CRYPT, 4, 4, 2, 4 ),
                           { performDwarf, planDwarf, Role::TANK, 2 } };

        entries[DRUID]
            = { makeInfo( Monster::DRUID, gettext_noop( "Druid" ),
                          gettext_noop( "Calls the dead. Stand on the mark to stop it. All of them fall apart when the druid dies." ), Theme::CRYPT, 4, 3, 1, 6 ),
                { performDruid, planDruid, Role::TRICKSTER, 2 } };
        entries[DRUID].pattern.die = dieAsDruid;

        entries[BONES] = { makeInfo( Monster::SKELETON, gettext_noop( "Risen Skeleton" ), gettext_noop( "Falls apart when the druid who called it dies." ), Theme::CRYPT,
                                     0, 1, 1, 0 ),
                           { performSkeleton, planMelee, Role::WEAK, 1 } };

        entries[BONES].pattern.die = dieAsBones;

        // Warrens.
        entries[GOBLIN] = { makeInfo( Monster::GOBLIN, gettext_noop( "Goblin" ), gettext_noop( "Fast and weak. Never comes alone." ), Theme::WARRENS, 1, 2, 1, 1 ),
                            { performGoblin, planMelee, Role::WEAK, 1 } };

        entries[ROGUE] = { makeInfo( Monster::ROGUE, gettext_noop( "Rogue" ),
                                     gettext_noop( "Strikes from the corner, steals gold and runs. Kill it to get more gold back." ), Theme::WARRENS, 3, 4, 1, 3 ),
                           { performRogue, planRogue, Role::TRICKSTER, 3 } };
        entries[ROGUE].pattern.hurt = hurtRogue;
        entries[ROGUE].pattern.die = dieAsRogue;

        entries[ORC] = { makeInfo( Monster::ORC, gettext_noop( "Orc" ), gettext_noop( "Shoots along rows and columns. Leave the line or let the others stand on it." ),
                                   Theme::WARRENS, 3, 4, 2, 3 ),
                         { performOrc, planOrc, Role::SHOOTER, 3 } };

        entries[WOLF]
            = { makeInfo( Monster::WOLF, gettext_noop( "Wolf" ),
                          gettext_noop( "Dashes along a line, then turns around and dashes back. Do not return to the line too early." ), Theme::WARRENS, 3, 4, 2, 3 ),
                { performWolf, planWolf, Role::HUNTER, 3 } };

        entries[BOAR] = { makeInfo( Monster::BOAR, gettext_noop( "Boar" ), gettext_noop( "Charges until something stops it. A wall stuns it, a chasm kills it." ),
                                    Theme::WARRENS, 3, 6, 2, 3 ),
                          { performBoar, planBoar, Role::HUNTER, 3 } };

        entries[OGRE] = { makeInfo( Monster::OGRE, gettext_noop( "Ogre" ), gettext_noop( "Swings a huge club at three tiles. Step back, then hit it while it rests." ),
                                    Theme::WARRENS, 5, 10, 3, 6 ),
                          { performOgre, planOgre, Role::TANK, 3 } };
        entries[OGRE].info.isHeavy = true;

        entries[TROLL] = { makeInfo( Monster::TROLL, gettext_noop( "Troll" ), gettext_noop( "Throws rocks. Heals quickly if you leave it alone, unless it burns." ),
                                     Theme::WARRENS, 5, 10, 2, 6 ),
                           { performTroll, planTroll, Role::SHOOTER, 4 } };
        entries[TROLL].info.isHeavy = true;
        entries[TROLL].pattern.hurt = hurtTroll;

        entries[UNICORN] = { makeInfo( Monster::UNICORN, gettext_noop( "Unicorn" ),
                                       gettext_noop( "Jumps like a knight in chess. It cannot hit you when you stand next to it." ), Theme::WARRENS, 4, 8, 2, 5 ),
                             { performUnicorn, planUnicorn, Role::HUNTER, 4 } };

        entries[CENTAUR] = { makeInfo( Monster::CENTAUR, gettext_noop( "Centaur" ), gettext_noop( "Shoots only along diagonals. Stand on a straight line with it." ),
                                       Theme::WARRENS, 3, 4, 2, 3 ),
                             { performCentaur, planCentaur, Role::SHOOTER, 3 } };

        entries[NOMAD] = { makeInfo( Monster::NOMAD, gettext_noop( "Nomad" ),
                                     gettext_noop( "Rides past you and cuts at both sides. Stand in front of the horse to stop it." ), Theme::WARRENS, 4, 5, 2, 4 ),
                           { performNomad, planNomad, Role::HUNTER, 3 } };

        entries[HALFLING] = { makeInfo( Monster::HALFLING, gettext_noop( "Halfling" ), gettext_noop( "Throws bombs that hurt everybody. Leave them to its friends." ),
                                        Theme::WARRENS, 2, 3, 1, 3 ),
                              { performHalfling, planHalfling, Role::SHOOTER, 3 } };

        entries[ROC]
            = { makeInfo( Monster::ROC, gettext_noop( "Roc" ),
                          gettext_noop( "The wind from its wings blows everybody away. Stand so that it blows your enemies into a chasm." ), Theme::WARRENS, 5, 9, 1, 6 ),
                { performRoc, planRoc, Role::TRICKSTER, 4 } };
        entries[ROC].info.isFlying = true;
        entries[ROC].info.isHeavy = true;

        // Furnace.
        entries[SPRITE] = { makeInfo( Monster::SPRITE, gettext_noop( "Sprite" ),
                                      gettext_noop( "Flies and stings only diagonally. Catch it when it is right in front of you." ), Theme::FURNACE, 2, 5, 1, 2 ),
                            { performSprite, planSprite, Role::WEAK, 5 } };
        entries[SPRITE].info.isFlying = true;

        entries[GARGOYLE] = { makeInfo( Monster::GARGOYLE, gettext_noop( "Gargoyle" ),
                                        gettext_noop( "A statue until you come close. Dives from two tiles away in any direction." ), Theme::FURNACE, 3, 8, 2, 4 ),
                              { performGargoyle, planGargoyle, Role::HUNTER, 5 } };
        entries[GARGOYLE].info.isFlying = true;
        entries[GARGOYLE].pattern.hurt = hurtGargoyle;

        entries[FIRE_ELEMENTAL] = { makeInfo( Monster::FIRE_ELEMENT, gettext_noop( "Fire Elemental" ),
                                              gettext_noop( "Leaves burning tiles behind and sets you on fire. Do not follow it." ), Theme::FURNACE, 3, 7, 1, 4 ),
                                    { performFireElemental, planMelee, Role::WEAK, 5 } };

        entries[EARTH_ELEMENTAL] = { makeInfo( Monster::EARTH_ELEMENT, gettext_noop( "Earth Elemental" ),
                                               gettext_noop( "Its shock wave is a ring. Jump inside or outside of it." ), Theme::FURNACE, 5, 15, 3, 6 ),
                                     { performEarthElemental, planEarthElemental, Role::TANK, 5 } };
        entries[EARTH_ELEMENTAL].info.isHeavy = true;

        entries[AIR_ELEMENTAL]
            = { makeInfo( Monster::AIR_ELEMENT, gettext_noop( "Air Elemental" ),
                          gettext_noop( "Appears on your line and strikes with a cross of lightning. Stand diagonally, but not in water." ), Theme::FURNACE, 4, 7, 2, 5 ),
                { performAirElemental, planAirElemental, Role::SHOOTER, 5 } };
        entries[AIR_ELEMENTAL].info.isFlying = true;

        entries[MINOTAUR]
            = { makeInfo( Monster::MINOTAUR, gettext_noop( "Minotaur" ),
                          gettext_noop( "A whirlwind that follows you for three turns. Retreat, then hit it while it is dizzy." ), Theme::FURNACE, 6, 15, 4, 8 ),
                { performMinotaur, planMinotaur, Role::TANK, 6 } };

        entries[MEDUSA] = { makeInfo( Monster::MEDUSA, gettext_noop( "Medusa" ),
                                      gettext_noop( "Turns you to stone if you are on her line and look at her. Leave or look away." ), Theme::FURNACE, 4, 8, 1, 5 ),
                            { performMedusa, planMedusa, Role::TRICKSTER, 5 } };

        entries[GENIE] = { makeInfo( Monster::GENIE, gettext_noop( "Genie" ),
                                     gettext_noop( "Appears next to you and takes half of your health. It is tired when it misses." ), Theme::FURNACE, 5, 8, 3, 7 ),
                           { performGenie, planGenie, Role::TRICKSTER, 6 } };
        entries[GENIE].info.isFlying = true;

        entries[IRON_GOLEM] = { makeInfo( Monster::IRON_GOLEM, gettext_noop( "Iron Golem" ),
                                          gettext_noop( "Repeats your steps, even into a chasm or through its friends. Stand still and it comes to crush you." ),
                                          Theme::FURNACE, 5, 16, 4, 6 ),
                                { performIronGolem, planIronGolem, Role::TANK, 5 } };
        entries[IRON_GOLEM].info.isHeavy = true;

        entries[PHOENIX] = { makeInfo( Monster::PHOENIX, gettext_noop( "Phoenix" ),
                                       gettext_noop( "Flies through you and leaves fire. Hit its ashes before it rises again. Water puts it out at once." ),
                                       Theme::FURNACE, 5, 8, 2, 7 ),
                             { performPhoenix, planPhoenix, Role::HUNTER, 5 } };
        entries[PHOENIX].info.isFlying = true;

        entries[WATER_ELEMENTAL]
            = { makeInfo( Monster::WATER_ELEMENT, gettext_noop( "Water Elemental" ),
                          gettext_noop( "Every wound divides it into two. One strong blow is better than many weak ones." ), Theme::FURNACE, 3, 8, 1, 2 ),
                { performWaterElemental, planMelee, Role::WEAK, 5 } };
        entries[WATER_ELEMENTAL].pattern.hurt = hurtWaterElemental;

        // Bosses.
        entries[BONE_DRAGON] = { makeInfo( Monster::BONE_DRAGON, gettext_noop( "Bone Dragon" ), gettext_noop( "Keep moving when bones fall. Hit it when it lands." ),
                                           Theme::CRYPT, 0, 28, 2, 40 ),
                                 { performBoss, planBoss, Role::BOSS, 2 } };

        entries[LICH_LORD] = { makeInfo( Monster::POWER_LICH, gettext_noop( "Lich Lord" ),
                                         gettext_noop( "His servants protect him. Destroy them all and he is helpless for a while." ), Theme::CRYPT, 0, 24, 1, 40 ),
                               { performBoss, planBoss, Role::BOSS, 2 } };

        entries[CYCLOPS]
            = { makeInfo( Monster::CYCLOPS, gettext_noop( "Cyclops" ),
                          gettext_noop( "Leave the line of its eye or hide behind a stone: the big ray comes back and blinds it." ), Theme::WARRENS, 0, 60, 2, 70 ),
                { performBoss, planBoss, Role::BOSS, 4 } };

        entries[HYDRA] = { makeInfo( Monster::HYDRA, gettext_noop( "Hydra" ),
                                     gettext_noop( "Its heads bite three times in a row. Avoid all of them and the necks are tangled." ), Theme::WARRENS, 0, 60, 2, 70 ),
                           { performBoss, planBoss, Role::BOSS, 4 } };

        entries[TITAN]
            = { makeInfo( Monster::TITAN, gettext_noop( "Titan" ),
                          gettext_noop( "Stay out of the water when he throws lightning. He is exhausted after the biggest bolt." ), Theme::FURNACE, 0, 105, 3, 150 ),
                { performBoss, planBoss, Role::BOSS, 6 } };

        entries[BLACK_DRAGON]
            = { makeInfo( Monster::BLACK_DRAGON, gettext_noop( "Black Dragon" ),
                          gettext_noop( "When it breathes in, get out of the way. Its claws are stuck in the floor after a jump." ), Theme::FURNACE, 0, 110, 3, 150 ),
                { performBoss, planBoss, Role::BOSS, 6 } };

        for ( const int32_t kind : { BONE_DRAGON, LICH_LORD, CYCLOPS, HYDRA, BLACK_DRAGON, TITAN } ) {
            entries[static_cast<size_t>( kind )].info.isBoss = true;
            entries[static_cast<size_t>( kind )].info.isHeavy = true;
        }
        entries[BONE_DRAGON].info.isFlying = true;
        entries[BLACK_DRAGON].info.isFlying = true;

        for ( size_t i = 0; i < entries.size(); ++i ) {
            entries[i].info.kind = static_cast<int32_t>( i );
        }

        // Everything below is for the real time.
        const std::vector<std::pair<EnemyKind, Pace>> paces{
            // Slow walkers.
            { SKELETON, { 470, 600, 450 } },
            { ZOMBIE, { 620, 680, 500 } },
            { PLAGUE_ZOMBIE, { 520, 600, 450 } },
            { BONES, { 430, 600, 450 } },
            { DWARF, { 480, 600, 800 } },
            { OGRE, { 560, 800, 500 } },
            { MUMMY, { 560, 620, 450 } },
            { TROLL, { 560, 700, 500 } },
            { EARTH_ELEMENTAL, { 520, 700, 450 } },
            { IRON_GOLEM, { 400, 700, 450 } },
            { LICH, { 480, 760, 500 } },
            { DRUID, { 480, 700, 500 } },
            { MEDUSA, { 460, 800, 450 } },
            // Fast ones.
            { GHOST, { 330, 560, 500 } },
            { VAMPIRE, { 260, 560, 450 } },
            { GOBLIN, { 290, 540, 400 } },
            { ROGUE, { 270, 540, 400 } },
            { WOLF, { 270, 560, 380 } },
            { BOAR, { 330, 640, 450 } },
            { UNICORN, { 480, 600, 400 } },
            { NOMAD, { 270, 620, 400 } },
            { ORC, { 380, 600, 500 } },
            { CENTAUR, { 250, 600, 450 } },
            { HALFLING, { 340, 600, 500 } },
            { ROC, { 360, 680, 450 } },
            { SPRITE, { 250, 540, 350 } },
            { GARGOYLE, { 300, 540, 400 } },
            { FIRE_ELEMENTAL, { 310, 580, 400 } },
            { WATER_ELEMENTAL, { 380, 560, 400 } },
            { AIR_ELEMENTAL, { 400, 680, 450 } },
            { MINOTAUR, { 300, 560, 450 } },
            { GENIE, { 380, 620, 450 } },
            { PHOENIX, { 280, 600, 400 } },
        };
        for ( const auto & [kind, pace] : paces ) {
            entries[kind].pattern.pace = pace;
        }

        const std::vector<std::pair<EnemyKind, const char *>> descriptions{
            { SKELETON, gettext_noop( "Slow and simple. Leave the red tile, then hit it." ) },
            { ZOMBIE, gettext_noop( "Lunges three tiles ahead. Step aside, then hit it." ) },
            { VAMPIRE, gettext_noop( "Flies around you, then dives and heals itself with your blood. Hit it after it misses." ) },
            { MUMMY, gettext_noop( "Throws bandages that pull you close. Its curse makes every blow more painful." ) },
            { LICH, gettext_noop( "Throws clouds and balls of death from afar. Get close." ) },
            { GOBLIN, gettext_noop( "Fast and weak. Never comes alone and attacks from all sides." ) },
            { ORC, gettext_noop( "Keeps its distance and shoots where you are going. Change your direction often." ) },
            { OGRE, gettext_noop( "Jumps from afar and swings a huge club. Hit it when it lands." ) },
            { TROLL, gettext_noop( "Throws rocks that break into pieces at a wall. Heals if you leave it alone, unless it burns." ) },
            { CENTAUR, gettext_noop( "Gallops around you and shoots three arrows at once. Slip between them." ) },
            { FIRE_ELEMENTAL, gettext_noop( "Throws fireballs in four directions and leaves burning tiles behind. Do not follow it." ) },
            { MINOTAUR, gettext_noop( "A whirlwind that follows you for a while. Run, then hit it when it is dizzy." ) },
        };
        for ( const auto & [kind, text] : descriptions ) {
            entries[kind].info.fastDescription = text;
        }

        const auto setFight = [&entries]( const EnemyKind kind, void ( *fight )( World & world, Actor & self, const Intent & previous ),
                                          void ( *shoot )( World & world, Actor & self ) = nullptr ) {
            entries[kind].pattern.fight = fight;
            entries[kind].pattern.shoot = shoot;
        };
        for ( const EnemyKind kind : { SKELETON, PLAGUE_ZOMBIE, BONES, GOBLIN, WATER_ELEMENTAL } ) {
            setFight( kind, fightInCrowd );
        }
        setFight( ZOMBIE, fightAsZombie );
        setFight( VAMPIRE, fightAsVampire );
        setFight( MUMMY, fightAsMummy, shootBandage );
        setFight( LICH, fightAsLich, shootDeath );
        setFight( ORC, fightAsOrc, shootArrow );
        setFight( OGRE, fightAsOgre );
        setFight( TROLL, fightAsTroll, shootRock );
        setFight( CENTAUR, fightAsCentaur, shootVolley );
        setFight( FIRE_ELEMENTAL, fightAsFireElemental, shootFlames );
        for ( const EnemyKind kind : { BONE_DRAGON, LICH_LORD, CYCLOPS, HYDRA, BLACK_DRAGON, TITAN } ) {
            entries[kind].pattern.shoot = shootAsBoss;
        }

        return entries;
    }

    const std::vector<Entry> & getEntries()
    {
        static const std::vector<Entry> entries = makeEntries();
        return entries;
    }

    const Pattern & getPattern( const int32_t kind )
    {
        return getEntries()[static_cast<size_t>( kind )].pattern;
    }
}

namespace Dungeon
{
    const std::vector<EnemyInfo> & getEnemies()
    {
        static const std::vector<EnemyInfo> enemies = []() {
            std::vector<EnemyInfo> result;
            for ( const Entry & entry : getEntries() ) {
                result.push_back( entry.info );
            }
            return result;
        }();

        return enemies;
    }

    const EnemyInfo & getEnemy( const int32_t kind )
    {
        const std::vector<EnemyInfo> & enemies = getEnemies();
        assert( kind >= 0 && kind < static_cast<int32_t>( enemies.size() ) );

        return enemies[static_cast<size_t>( kind )];
    }

    Actor makeEnemy( const int32_t kind, const int32_t depth )
    {
        const EnemyInfo & info = getEnemy( kind );

        Actor actor;
        actor.kind = kind;
        actor.monsterId = info.monsterId;
        actor.hp = info.hp;
        actor.damage = info.damage;
        actor.isFlying = info.isFlying;
        actor.isGhost = info.isGhost;
        actor.isHeavy = info.isHeavy;
        actor.isBoss = info.isBoss;
        actor.isFireproof = ( kind == FIRE_ELEMENTAL || kind == PHOENIX || kind == IRON_GOLEM || kind == BLACK_DRAGON );

        // The hero gets a lot of artifacts, so everybody has to survive long enough to show what it can do.
        // The second floor is still a place to learn.
        const int32_t percent = info.isBoss ? ( depth - 2 ) * 110 : ( depth - 1 ) * ( depth > 2 ? 85 : 35 );
        actor.hp += ( info.hp * std::max( 0, percent ) + 50 ) / 100;

        // Every theme hits harder than the previous one.
        actor.damage += depth > 2 ? depth / 2 : 0;

        actor.maxHp = actor.hp;

        return actor;
    }

    void hardenEnemy( Actor & actor, const int32_t depth )
    {
        if ( actor.isHardened ) {
            return;
        }
        actor.isHardened = true;

        // For every floor: the health of usual enemies and bosses in percents and additional damage.
        constexpr std::array<int32_t, 6> healths{ 150, 170, 220, 300, 450, 600 };
        constexpr std::array<int32_t, 6> bossHealths{ 100, 150, 100, 230, 100, 350 };
        constexpr std::array<int32_t, 6> damages{ 0, 0, 0, 1, 2, 3 };
        constexpr std::array<int32_t, 6> bossDamages{ 0, 0, 0, 1, 0, 1 };

        const size_t index = static_cast<size_t>( std::clamp( depth, 1, 6 ) - 1 );
        const int32_t percent = actor.isBoss ? bossHealths[index] : healths[index];
        const int32_t lost = actor.maxHp - actor.hp;
        actor.maxHp = ( actor.maxHp * percent + 50 ) / 100;
        actor.hp = std::max( 1, actor.maxHp - lost );
        actor.damage += actor.isBoss ? bossDamages[index] : damages[index];
    }

    int32_t absorbDamage( World & world, Actor & target, const Damage & damage )
    {
        const bool isFalling = world.floor.at( target.pos ).type == TileType::CHASM && !target.isFlying;
        if ( target.kind < 0 || isFalling ) {
            return damage.amount;
        }

        if ( target.guard > 0 ) {
            --target.guard;
            world.addFloatingText( target.pos, _( "Shield!" ) );
            return 0;
        }

        if ( isProtectedByBones( world, target ) ) {
            world.addFloatingText( target.pos, _( "Protected!" ) );
            return 0;
        }

        if ( isBehindShield( target, damage ) ) {
            world.addFloatingText( target.pos, _( "Blocked!" ) );
            return 0;
        }

        const int32_t expected = ( damage.amount + ( target.has( Status::MARK ) ? 1 : 0 ) ) * ( target.has( Status::FROZEN ) ? 2 : 1 );
        if ( target.kind == PHOENIX && target.phase != 1 && expected >= target.hp && world.floor.at( target.pos ).type != TileType::WATER ) {
            world.addFloatingText( target.pos, _( "Ashes!" ) );
            target.hp = 1;
            target.phase = 1;
            target.timer = 0;
            target[Status::FROZEN] = 0;
            target[Status::STUN] = 0;
            world.addStatus( target, Status::STUN, ashesTurns );
            return 0;
        }

        return damage.amount;
    }

    void makeElite( Actor & actor )
    {
        if ( actor.isBoss || actor.isElite ) {
            return;
        }

        // The choice is always the same for the same place, so the runs are repeatable.
        std::vector<Trait> traits{ Trait::EXPLOSIVE, Trait::GUARDIAN, Trait::FIERY, Trait::SWIFT, Trait::BLINKING };
        if ( actor.kind != WATER_ELEMENTAL ) {
            traits.push_back( Trait::SPLITTING );
        }

        const uint32_t hash = static_cast<uint32_t>( actor.pos.x * 31 + actor.pos.y * 17 + actor.kind * 7 + actor.id * 13 );
        actor.trait = traits[hash % traits.size()];
        actor.isElite = true;
        actor.isFireproof = actor.isFireproof || actor.trait == Trait::FIERY;
        actor.maxHp += std::max( 1, actor.maxHp / 3 );
        actor.hp = actor.maxHp;
    }

    const char * getTraitName( const Trait trait )
    {
        switch ( trait ) {
        case Trait::EXPLOSIVE:
            return gettext_noop( "Explosive" );
        case Trait::SPLITTING:
            return gettext_noop( "Splitting" );
        case Trait::GUARDIAN:
            return gettext_noop( "Guardian" );
        case Trait::FIERY:
            return gettext_noop( "Fiery" );
        case Trait::SWIFT:
            return gettext_noop( "Swift" );
        case Trait::BLINKING:
            return gettext_noop( "Blinking" );
        default:
            break;
        }

        return "";
    }

    const char * getTraitDescription( const Trait trait )
    {
        switch ( trait ) {
        case Trait::EXPLOSIVE:
            return gettext_noop( "Leaves a burning bomb when it dies." );
        case Trait::SPLITTING:
            return gettext_noop( "Two smaller ones appear when it dies." );
        case Trait::GUARDIAN:
            return gettext_noop( "Gives shields to its friends. Kill it first." );
        case Trait::FIERY:
            return gettext_noop( "Leaves fire behind." );
        case Trait::SWIFT:
            return gettext_noop( "Moves twice as fast." );
        case Trait::BLINKING:
            return gettext_noop( "Disappears after every wound." );
        default:
            break;
        }

        return "";
    }

    std::string getActorName( const Actor & actor )
    {
        if ( actor.kind < 0 ) {
            return {};
        }

        std::string name = _( getEnemy( actor.kind ).name );
        if ( actor.trait != Trait::NONE ) {
            name = std::string( _( getTraitName( actor.trait ) ) ) + ' ' + name;
        }

        return name;
    }

    std::vector<int32_t> getRandomGroup( World & world, const int32_t budget )
    {
        // Every group has a main idea: one slow and strong enemy, one shooter, one trickster... and weak ones to fill the room. All of them together ask the player
        // for a decision, but two of the same kind of trouble are not fun.
        constexpr size_t maxSize{ 8 };

        std::vector<int32_t> result;
        // Deeper floors are more crowded.
        int32_t left = std::max( 1, budget + budget * ( world.depth - 1 ) * 18 / 100 );

        const auto add = [&world, &result, &left]( const Role role ) {
            if ( result.size() >= maxSize ) {
                return false;
            }

            std::vector<int32_t> kinds;
            for ( const Entry & entry : getEntries() ) {
                if ( entry.info.cost > 0 && entry.info.cost <= left && entry.info.theme == world.floor.enemyTheme && entry.pattern.role == role
                     && entry.pattern.minDepth <= world.depth + ( world.floor.event == FloorEvent::INVASION ? 2 : 0 ) ) {
                    kinds.push_back( entry.info.kind );
                }
            }

            if ( kinds.empty() ) {
                return false;
            }

            const int32_t kind = kinds[static_cast<size_t>( world.random( 0, static_cast<int32_t>( kinds.size() ) - 1 ) )];
            result.push_back( kind );
            left -= getEnemy( kind ).cost;

            return true;
        };

        // Sometimes it is just a crowd.
        const bool isCrowd = world.chance( 15 );

        if ( !isCrowd ) {
            std::array<Role, 4> roles{ Role::TANK, Role::SHOOTER, Role::HUNTER, Role::TRICKSTER };
            for ( size_t i = roles.size() - 1; i > 0; --i ) {
                std::swap( roles[i], roles[static_cast<size_t>( world.random( 0, static_cast<int32_t>( i ) ) )] );
            }

            const int32_t roleCount = budget < 5 ? 1 : ( budget < 9 ? 2 : ( budget < 14 ? 3 : 4 ) );
            for ( int32_t i = 0; i < roleCount; ++i ) {
                add( roles[static_cast<size_t>( i )] );
            }
        }

        while ( left > 0 && result.size() < maxSize ) {
            if ( !( world.chance( isCrowd ? 100 : 70 ) && add( Role::WEAK ) ) && !add( Role::HUNTER ) && !add( Role::WEAK ) ) {
                break;
            }
        }

        if ( result.empty() ) {
            // The budget is too small for everybody, but the room must not be empty.
            result.push_back( world.floor.enemyTheme == Theme::CRYPT ? SKELETON : ( world.floor.enemyTheme == Theme::WARRENS ? GOBLIN : SPRITE ) );
        }

        return result;
    }

    int32_t getRandomBossKind( World & world )
    {
        const int32_t kind = getBossKind( world.depth );
        if ( kind < 0 || world.chance( 50 ) ) {
            return kind;
        }

        return kind == BONE_DRAGON ? LICH_LORD : ( kind == CYCLOPS ? HYDRA : TITAN );
    }

    int32_t getBossKind( const int32_t depth )
    {
        switch ( depth ) {
        case 2:
            return BONE_DRAGON;
        case 4:
            return CYCLOPS;
        case 6:
            return BLACK_DRAGON;
        default:
            return -1;
        }
    }
}
