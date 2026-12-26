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

#include "dungeon_world.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <tuple>
#include <utility>

#include "dungeon_enemies.h"
#include "dungeon_heroes.h"
#include "dungeon_items.h"
#include "dungeon_map.h"
#include "dungeon_map_rooms.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // The doors of such rooms are closed until the fight or the trial is over.
    bool isLockingRoom( const RoomType type )
    {
        return type == RoomType::ARENA || type == RoomType::BOSS || type == RoomType::DUEL || type == RoomType::FLAMES || type == RoomType::SIEGE;
    }

    // The hero always sees what is close to burning torches on the walls, even from far away.
    constexpr int32_t maxSightRange{ 14 };
    constexpr int32_t wallTorchLightRadius{ 3 };

    constexpr int32_t comboDuration{ 7 };
    // The hero kills much faster when nobody waits for him.
    constexpr int32_t realTimeComboDuration{ 5 };
    constexpr int32_t maxConsumables{ 9 };

    // How far enemies notice the hero.
    constexpr int32_t enemySightRange{ 8 };

    bool isSolid( const TileType type )
    {
        switch ( type ) {
        case TileType::NOTHING:
        case TileType::WALL:
        case TileType::CRACKED_WALL:
        case TileType::CLOSED_BARS:
        case TileType::LOCKED_DOOR:
            return true;
        default:
            return false;
        }
    }

    // The middle of a tile in units of shots.
    Pos getTileCenter( const Pos & pos )
    {
        return { pos.x * shotTileSize + shotTileSize / 2, pos.y * shotTileSize + shotTileSize / 2 };
    }

    Pos getShotTile( const Pos & place )
    {
        const auto divide = []( const int32_t value ) { return value >= 0 ? value / shotTileSize : -1; };
        return { divide( place.x ), divide( place.y ) };
    }

    // Fear and charm become weaker.
    void calmDown( Actor & enemy )
    {
        for ( const Status status : { Status::FEAR, Status::CHARM } ) {
            if ( enemy.has( status ) ) {
                --enemy[status];
                if ( !enemy.has( status ) ) {
                    // It was going to do something else.
                    enemy.intent = {};
                }
            }
        }
    }

    Projectile getProjectile( const Element element, const HeroType type )
    {
        switch ( element ) {
        case Element::FIRE:
            return Projectile::FIREBALL;
        case Element::ICE:
            return Projectile::ICE;
        case Element::LIGHTNING:
            return Projectile::LIGHTNING;
        case Element::PHYSICAL:
            return type == HeroType::MAGE ? Projectile::MAGIC : Projectile::ARROW;
        default:
            return Projectile::MAGIC;
        }
    }
}

namespace Dungeon
{
    int32_t getDistance( const Pos & from, const Pos & to )
    {
        return std::abs( from.x - to.x ) + std::abs( from.y - to.y );
    }

    int32_t getRange( const Pos & from, const Pos & to )
    {
        return std::max( std::abs( from.x - to.x ), std::abs( from.y - to.y ) );
    }

    Pos getDirection( const Pos & from, const Pos & to )
    {
        const Pos difference = to - from;
        if ( std::abs( difference.x ) >= std::abs( difference.y ) ) {
            return { difference.x < 0 ? -1 : 1, 0 };
        }

        return { 0, difference.y < 0 ? -1 : 1 };
    }

    const Cell & Floor::at( const Pos & pos ) const
    {
        static const Cell outside;

        return isInside( pos ) ? cells[static_cast<size_t>( pos.y ) * width + pos.x] : outside;
    }

    Cell & Floor::at( const Pos & pos )
    {
        // Changes of this cell are ignored.
        static Cell outside;

        if ( !isInside( pos ) ) {
            outside = {};
            return outside;
        }

        return cells[static_cast<size_t>( pos.y ) * width + pos.x];
    }

    World::World( const HeroType type, const uint32_t seed, std::vector<int32_t> locked /* = {} */ )
        : heroType( type )
        , lockedItems( std::move( locked ) )
        , _generator( seed )
    {
        // Items can give other items, references to them must stay valid.
        items.reserve( 256 );

        hero.id = heroId;
        hero.isAwake = true;

        updateStats();
        hero.hp = hero.maxHp;

        eventDepth = random( 2, floorCount - 1 );

        _enterFloor( 1 );
    }

    int32_t World::random( const int32_t from, const int32_t to )
    {
        if ( to <= from ) {
            return from;
        }

        return from + static_cast<int32_t>( Rand::uniformIntDistribution( 0, static_cast<uint32_t>( to - from ), _generator ) );
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Events

    void World::addEvent( Event event )
    {
        event.step = _step;
        _events.emplace_back( std::move( event ) );
    }

    void World::addMessage( std::string text )
    {
        Event event;
        event.type = EventType::MESSAGE;
        event.text = std::move( text );
        addEvent( std::move( event ) );
    }

    void World::addFloatingText( const Pos & pos, std::string text )
    {
        Event event;
        event.type = EventType::FLOATING_TEXT;
        event.to = pos;
        event.text = std::move( text );
        addEvent( std::move( event ) );
    }

    void World::addBanner( const std::string & title, const std::string & text, const bool isRed )
    {
        Event event;
        event.type = EventType::BANNER;
        event.to = hero.pos;
        event.text = title + "\n" + text;
        event.flag = isRed;
        addEvent( std::move( event ) );
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Information

    int32_t World::getTicks( const int32_t milliseconds ) const
    {
        return std::max( 1, static_cast<int32_t>( std::ceil( milliseconds * clockGroupCount / _getUsualTurnDuration() - 0.15 ) ) );
    }

    Pos World::getHeroPlace() const
    {
        return _heroPlaces.front();
    }

    Pos World::getHeroSpeed() const
    {
        constexpr int32_t period{ static_cast<int32_t>( std::tuple_size<decltype( _heroPlaces )>::value ) - 1 };
        const Pos way = _heroPlaces.front() - _heroPlaces.back();
        if ( getRange( {}, way ) > shotTileSize * 5 / 2 ) {
            // It was a jump.
            return {};
        }
        return { way.x / period, way.y / period };
    }

    int32_t World::getLightRadius() const
    {
        if ( torch <= 0 ) {
            return 2;
        }

        // The light stays bright for a long time and then shrinks.
        const int32_t dimmed = stats.lightRadius * ( 40 + torch * 60 / ( maxTorch * 6 / 10 ) ) / 100;
        return std::clamp( dimmed, 3, floor.event == FloorEvent::DARKNESS ? 3 : std::max( 3, stats.lightRadius ) );
    }

    bool World::areSpikesUp( const Pos & pos ) const
    {
        const Cell & cell = floor.at( pos );
        return cell.type == TileType::SPIKES && ( cell.variant == 0 || ( run.turns + cell.variant ) % 2 == 0 );
    }

    int32_t World::getPrice( const Pickup & pickup ) const
    {
        if ( pickup.goldPrice <= 0 ) {
            return 0;
        }

        return std::max( 1, pickup.goldPrice * ( 100 - std::clamp( stats.shopDiscount, 0, 100 ) ) / 100 );
    }

    bool World::isHostile( const Actor & actor )
    {
        return actor.id != heroId && !actor.isAlly && !actor.has( Status::CHARM );
    }

    Actor * World::getActorAt( const Pos & pos )
    {
        if ( hero.pos == pos ) {
            return &hero;
        }

        for ( Actor & enemy : enemies ) {
            if ( enemy.pos == pos && enemy.isAlive() ) {
                return &enemy;
            }
        }

        return nullptr;
    }

    Actor * World::getActorById( const int32_t id )
    {
        if ( id == heroId ) {
            return &hero;
        }

        for ( Actor & enemy : enemies ) {
            if ( enemy.id == id && enemy.isAlive() ) {
                return &enemy;
            }
        }

        return nullptr;
    }

    bool World::isPassable( const Pos & pos, const Actor & actor ) const
    {
        const TileType type = floor.at( pos ).type;

        switch ( type ) {
        case TileType::NOTHING:
        case TileType::CLOSED_BARS:
        case TileType::OBJECT:
            return false;
        case TileType::WALL:
        case TileType::CRACKED_WALL:
        case TileType::LOCKED_DOOR:
            // The outer border must stay closed, otherwise ghosts leave the floor.
            return actor.isGhost && pos.x > 0 && pos.y > 0 && pos.x < floor.width - 1 && pos.y < floor.height - 1;
        case TileType::CHASM:
            return actor.isFlying || actor.isGhost;
        case TileType::WATER:
            // Nobody goes into deep water by himself, but those who were thrown there can swim out.
            return actor.isFlying || actor.isGhost || floor.at( actor.pos ).type == TileType::WATER;
        case TileType::STAIRS:
            return actor.id == heroId;
        default:
            return true;
        }
    }

    bool World::isFree( const Pos & pos, const Actor & actor )
    {
        if ( !isPassable( pos, actor ) || getActorAt( pos ) != nullptr ) {
            return false;
        }

        return std::none_of( _newEnemies.begin(), _newEnemies.end(), [&pos]( const Actor & enemy ) { return enemy.pos == pos; } );
    }

    bool World::isOpaque( const Pos & pos ) const
    {
        const TileType type = floor.at( pos ).type;
        // It is possible to see through bars, but not to shoot: it would be too easy to kill everybody from the outside.
        return isSolid( type );
    }

    bool World::hasLineOfSight( const Pos & from, const Pos & to ) const
    {
        const auto isClear = [this]( const Pos & start, const Pos & end ) {
            const int32_t dx = std::abs( end.x - start.x );
            const int32_t dy = std::abs( end.y - start.y );
            const int32_t stepX = start.x < end.x ? 1 : -1;
            const int32_t stepY = start.y < end.y ? 1 : -1;

            int32_t error = dx - dy;
            Pos pos = start;

            while ( pos != end ) {
                if ( pos != start && isOpaque( pos ) ) {
                    return false;
                }

                const int32_t doubled = error * 2;
                if ( doubled > -dy ) {
                    error -= dy;
                    pos.x += stepX;
                }
                if ( doubled < dx ) {
                    error += dx;
                    pos.y += stepY;
                }
            }

            return true;
        };

        return isClear( from, to ) || isClear( to, from );
    }

    std::vector<Actor *> World::getVisibleEnemies()
    {
        std::vector<Actor *> result;

        for ( Actor & enemy : enemies ) {
            if ( enemy.isAlive() && isHostile( enemy ) && floor.at( enemy.pos ).isVisible ) {
                result.push_back( &enemy );
            }
        }

        return result;
    }

    std::vector<Actor *> World::getEnemiesAround( const Pos & center, const int32_t range )
    {
        std::vector<Actor *> result;

        for ( Actor & enemy : enemies ) {
            if ( enemy.isAlive() && isHostile( enemy ) && getRange( center, enemy.pos ) <= range && hasLineOfSight( center, enemy.pos ) ) {
                result.push_back( &enemy );
            }
        }

        return result;
    }

    Actor * World::getNearestEnemy( const Pos & center, const int32_t range, const int32_t exceptId /* = 0 */ )
    {
        Actor * result = nullptr;
        int32_t bestDistance = std::numeric_limits<int32_t>::max();

        for ( Actor * enemy : getEnemiesAround( center, range ) ) {
            const int32_t distance = getDistance( center, enemy->pos );
            if ( enemy->id != exceptId && distance < bestDistance ) {
                bestDistance = distance;
                result = enemy;
            }
        }

        return result;
    }

    Pos World::getStepTowards( const Actor & actor, const Pos & target )
    {
        if ( actor.pos == target ) {
            return {};
        }

        const size_t size = floor.cells.size();
        const auto getIndex = [this]( const Pos & pos ) { return static_cast<size_t>( pos.y ) * floor.width + pos.x; };

        // Others are obstacles.
        std::vector<uint8_t> isOccupied( size, 0 );
        const auto occupy = [this, &isOccupied, &getIndex]( const Actor & other ) {
            if ( other.isAlive() && floor.isInside( other.pos ) ) {
                isOccupied[getIndex( other.pos )] = 1;
            }
        };

        std::for_each( enemies.begin(), enemies.end(), occupy );
        std::for_each( _newEnemies.begin(), _newEnemies.end(), occupy );
        occupy( hero );

        // The main direction goes first to make the movement look natural.
        std::array<Pos, 4> directions = directions4;
        const Pos main = getDirection( actor.pos, target );
        std::stable_sort( directions.begin(), directions.end(), [&main]( const Pos & left, const Pos & right ) { return left == main && right != main; } );

        std::vector<int32_t> previous;
        std::vector<Pos> queue;
        queue.reserve( size );

        // Creatures try to avoid danger and others at first.
        for ( int32_t attempt = 0; attempt < 3; ++attempt ) {
            previous.assign( size, -1 );
            queue.clear();

            queue.push_back( actor.pos );
            previous[getIndex( actor.pos )] = static_cast<int32_t>( getIndex( actor.pos ) );

            for ( size_t i = 0; i < queue.size(); ++i ) {
                const Pos current = queue[i];

                for ( const Pos & direction : directions ) {
                    const Pos next = current + direction;
                    if ( !floor.isInside( next ) || previous[getIndex( next )] >= 0 ) {
                        continue;
                    }

                    if ( next == target ) {
                        Pos step = next;
                        Pos before = current;
                        while ( before != actor.pos ) {
                            step = before;
                            const int32_t index = previous[getIndex( before )];
                            before = { index % floor.width, index / floor.width };
                        }

                        // The last attempt ignores others, so the first step can be occupied.
                        return ( step == target || isOccupied[getIndex( step )] == 0 ) ? step - actor.pos : Pos{};
                    }

                    if ( !isPassable( next, actor ) || ( attempt < 2 && isOccupied[getIndex( next )] != 0 ) ) {
                        continue;
                    }

                    const Cell & cell = floor.at( next );
                    if ( attempt < 2 && !actor.isFlying && !actor.isFireproof && cell.fire == eternalFire ) {
                        continue;
                    }
                    if ( attempt == 0 && !actor.isFlying && ( cell.type == TileType::SPIKES || cell.fire > 0 || cell.poison > 0 ) ) {
                        continue;
                    }

                    previous[getIndex( next )] = static_cast<int32_t>( getIndex( current ) );
                    queue.push_back( next );
                }
            }
        }

        return {};
    }

    Pos World::getStepAway( const Actor & actor, const Pos & target )
    {
        const auto getSquare = [&target]( const Pos & pos ) {
            const Pos difference = pos - target;
            return difference.x * difference.x + difference.y * difference.y;
        };

        Pos result;
        int32_t best = getSquare( actor.pos );

        for ( const Pos & direction : directions4 ) {
            const Pos next = actor.pos + direction;
            const int32_t distance = getSquare( next );

            if ( distance > best && isFree( next, actor ) && floor.at( next ).fire == 0 && floor.at( next ).type != TileType::SPIKES ) {
                best = distance;
                result = direction;
            }
        }

        return result;
    }

    Actor * World::findTarget( const Pos & from, const Pos & direction, const int32_t range, const bool isHeroShooting )
    {
        if ( isHeroShooting && _struckId != 0 && from == hero.pos && direction == hero.facing ) {
            Actor * actor = getActorById( _struckId );
            if ( actor != nullptr && actor->isAlive() ) {
                return actor;
            }
        }

        Pos pos = from;

        for ( int32_t i = 0; i < range; ++i ) {
            pos = pos + direction;

            if ( isOpaque( pos ) ) {
                return nullptr;
            }

            Actor * actor = getActorAt( pos );
            if ( actor != nullptr && ( !isHeroShooting || isHostile( *actor ) ) ) {
                return actor;
            }
        }

        return nullptr;
    }

    void World::updateVision()
    {
        const int32_t radius = getLightRadius();

        std::vector<uint8_t> isLit( floor.cells.size(), 0 );
        const auto getIndex = [this]( const Pos & pos ) { return static_cast<size_t>( pos.y ) * floor.width + pos.x; };

        const auto addLight = [this, &isLit, &getIndex]( const Pos & center, const int32_t lightRadius ) {
            for ( int32_t y = center.y - lightRadius; y <= center.y + lightRadius; ++y ) {
                for ( int32_t x = center.x - lightRadius; x <= center.x + lightRadius; ++x ) {
                    const Pos pos{ x, y };
                    const Pos difference = pos - center;
                    if ( floor.isInside( pos ) && difference.x * difference.x + difference.y * difference.y <= lightRadius * ( lightRadius + 1 )
                         && hasLineOfSight( center, pos ) ) {
                        isLit[getIndex( pos )] = 1;
                    }
                }
            }
        };

        for ( int32_t y = hero.pos.y - maxSightRange - 2; y <= hero.pos.y + maxSightRange + 2; ++y ) {
            for ( int32_t x = hero.pos.x - maxSightRange - 2; x <= hero.pos.x + maxSightRange + 2; ++x ) {
                const Pos pos{ x, y };
                const Cell & cell = floor.at( pos );

                if ( cell.torch == WallTorch::BURNING ) {
                    // The fire hangs on the front side of the wall, but the wall can have only its back side open.
                    addLight( isOpaque( { x, y + 1 } ) ? pos : Pos{ x, y + 1 }, wallTorchLightRadius );
                }
                else if ( cell.fire > 0 ) {
                    addLight( pos, 1 );
                }
            }
        }

        addLight( hero.pos, radius );

        for ( Cell & cell : floor.cells ) {
            cell.isVisible = false;
        }

        for ( int32_t y = hero.pos.y - maxSightRange; y <= hero.pos.y + maxSightRange; ++y ) {
            for ( int32_t x = hero.pos.x - maxSightRange; x <= hero.pos.x + maxSightRange; ++x ) {
                const Pos pos{ x, y };
                if ( floor.isInside( pos ) && !isOpaque( pos ) && isLit[getIndex( pos )] != 0 && hasLineOfSight( hero.pos, pos ) ) {
                    floor.at( pos ).isVisible = true;
                }
            }
        }

        // Walls are visible when something in front of them is visible.
        for ( int32_t y = hero.pos.y - maxSightRange - 1; y <= hero.pos.y + maxSightRange + 1; ++y ) {
            for ( int32_t x = hero.pos.x - maxSightRange - 1; x <= hero.pos.x + maxSightRange + 1; ++x ) {
                const Pos pos{ x, y };
                if ( !floor.isInside( pos ) || !isOpaque( pos ) || floor.at( pos ).type == TileType::NOTHING ) {
                    continue;
                }

                for ( const Pos & direction : directions8 ) {
                    const Pos neighbour = pos + direction;
                    if ( !isOpaque( neighbour ) && floor.at( neighbour ).isVisible ) {
                        floor.at( pos ).isVisible = true;
                        break;
                    }
                }
            }
        }

        for ( Cell & cell : floor.cells ) {
            if ( cell.isVisible ) {
                cell.isExplored = true;
            }
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Health

    int32_t World::hurt( Actor & target, Damage damage )
    {
        if ( !target.isAlive() || damage.amount <= 0 || state != RunState::PLAYING ) {
            return 0;
        }

        const bool isHero = target.id == heroId;

        if ( damage.element == Element::FIRE && ( target.isFireproof || ( isHero && stats.isFireproof ) ) ) {
            return 0;
        }

        // Flames and poison are slow, they do not need this rule.
        const bool isSlowDamage = damage.sourceId == 0 && damage.element != Element::PHYSICAL;
        if ( isHero && isRealTime && !isSlowDamage && safeTicks > 0 ) {
            return 0;
        }

        Event event;
        event.actorId = target.id;
        event.monsterId = target.monsterId;
        event.from = target.pos - damage.direction;
        event.to = target.pos;
        event.element = damage.element;
        event.flag = damage.isCritical;

        if ( isHero ) {
            const auto dodge = [this, &event]() {
                event.type = EventType::DODGE;
                addEvent( event );
                return 0;
            };

            if ( damage.sourceId != 0 && chance( stats.dodgeChance ) ) {
                return dodge();
            }

            damage.amount = std::max( 1, damage.amount - stats.armor );

            for ( size_t i = 0; i < items.size() && damage.amount > 0; ++i ) {
                const ItemInfo & info = getItem( items[i].itemId );
                if ( info.onHurt != nullptr ) {
                    info.onHurt( *this, items[i], damage );
                }
            }

            if ( damage.amount <= 0 ) {
                return dodge();
            }

            const int32_t absorbed = std::min( shield, damage.amount );
            shield -= absorbed;
            damage.amount -= absorbed;

            if ( damage.amount <= 0 ) {
                return dodge();
            }

            // The effects above could have killed or changed something.
            if ( !hero.isAlive() ) {
                return 0;
            }

            event.type = EventType::HIT;
            event.value = damage.amount;
            addEvent( std::move( event ) );

            hero.hp -= cheats.isImmortal ? 0 : damage.amount;
            run.damageTaken += damage.amount;

            if ( isRealTime && !isSlowDamage ) {
                // A short time to understand what has happened. The one who was hit loses a half of his combo.
                safeTicks = getTicks( 700 );
                combo /= 2;
            }

            if ( hero.hp <= 0 ) {
                for ( size_t i = 0; i < items.size(); ++i ) {
                    const ItemInfo & info = getItem( items[i].itemId );
                    if ( info.onDeath != nullptr && info.onDeath( *this, items[i] ) && hero.hp > 0 ) {
                        return damage.amount;
                    }
                }

                _killHero( damage );
            }

            return damage.amount;
        }

        damage.amount = cheats.isOneHitKill && damage.sourceId == heroId ? std::max( damage.amount, target.hp ) : absorbDamage( *this, target, damage );
        if ( damage.amount <= 0 ) {
            target.isAwake = true;
            return 0;
        }

        if ( target.has( Status::MARK ) ) {
            ++damage.amount;
        }

        if ( target.has( Status::FROZEN ) && damage.element != Element::ICE ) {
            damage.amount *= 2;
            target[Status::FROZEN] = 0;
        }

        const bool isCausedByHero = damage.sourceId == heroId;

        event.type = EventType::HIT;
        event.value = damage.amount;
        addEvent( std::move( event ) );

        target.isAwake = true;

        const int32_t dealt = std::min( damage.amount, target.hp );
        target.hp -= damage.amount;
        const bool isLethal = target.hp <= 0;

        run.damageDealt += dealt;

        if ( isCausedByHero && damage.depth < maxChainDepth ) {
            for ( size_t i = 0; i < items.size(); ++i ) {
                const ItemInfo & info = getItem( items[i].itemId );
                if ( info.onHit != nullptr ) {
                    info.onHit( *this, items[i], target, damage );
                }
            }
        }

        if ( isLethal ) {
            // Somebody could have tried to heal it.
            target.hp = 0;
            _killActor( target, damage );
        }
        else if ( target.isAlive() && target.kind >= 0 ) {
            const EnemyInfo & info = getEnemy( target.kind );
            if ( info.onHurt != nullptr ) {
                info.onHurt( *this, target, damage );
            }
        }

        return dealt;
    }

    void World::heal( Actor & target, const int32_t amount )
    {
        const int32_t healed = std::min( amount, target.maxHp - target.hp );
        if ( healed <= 0 || ( target.id != heroId && !target.isAlive() ) ) {
            return;
        }

        target.hp += healed;

        Event event;
        event.type = EventType::HEAL;
        event.actorId = target.id;
        event.to = target.pos;
        event.value = healed;
        addEvent( std::move( event ) );
    }

    void World::addStatus( Actor & target, const Status status, const int32_t turns )
    {
        if ( !target.isAlive() || turns <= 0 || status == Status::COUNT ) {
            return;
        }

        int32_t duration = turns;

        if ( target.isBoss ) {
            if ( status == Status::CHARM || status == Status::FEAR ) {
                return;
            }
            if ( status == Status::STUN || status == Status::FROZEN ) {
                // Bosses must not stand still for the whole fight.
                if ( target.has( Status::STUN ) || target.has( Status::FROZEN ) || !chance( 50 ) ) {
                    return;
                }
                duration = 1;
            }
        }

        if ( status == Status::BURNING && ( target.isFireproof || ( target.id == heroId && stats.isFireproof ) || floor.at( target.pos ).type == TileType::WATER ) ) {
            return;
        }

        if ( status == Status::BURNING ) {
            target[Status::FROZEN] = 0;
        }

        // The attack that was being prepared is interrupted.
        if ( target.id != heroId && ( status == Status::STUN || status == Status::FROZEN || status == Status::FEAR || status == Status::CHARM ) ) {
            target.intent = {};
        }

        int16_t & value = target[status];
        value = static_cast<int16_t>( std::min( status == Status::POISON ? value + duration : std::max<int32_t>( value, duration ), 99 ) );

        Event event;
        event.type = EventType::STATUS;
        event.actorId = target.id;
        event.to = target.pos;
        event.value = static_cast<int32_t>( status );
        addEvent( std::move( event ) );
    }

    void World::_killHero( const Damage & damage )
    {
        hero.hp = 0;
        state = RunState::DEAD;

        run.killer.clear();
        for ( const Actor & enemy : enemies ) {
            if ( damage.sourceId != 0 && enemy.id == damage.sourceId && enemy.kind >= 0 ) {
                run.killer = _( getEnemy( enemy.kind ).name );
            }
        }

        if ( run.killer.empty() ) {
            if ( damage.element == Element::FIRE ) {
                run.killer = _( "fire" );
            }
            else if ( damage.element == Element::POISON ) {
                run.killer = _( "poison" );
            }
            else {
                run.killer = _( "a trap" );
            }
        }

        Event event;
        event.type = EventType::HERO_DIED;
        event.actorId = heroId;
        event.monsterId = hero.monsterId;
        event.to = hero.pos;
        addEvent( std::move( event ) );
    }

    void World::_killActor( Actor & actor, const Damage & damage )
    {
        Event event;
        event.type = EventType::DEATH;
        event.actorId = actor.id;
        event.monsterId = actor.monsterId;
        event.from = actor.pos - damage.direction;
        event.to = actor.pos;
        event.element = damage.element;
        event.flag = actor.isBoss;
        addEvent( std::move( event ) );

        const EnemyInfo * info = actor.kind >= 0 ? &getEnemy( actor.kind ) : nullptr;

        // Charmed creatures are still enemies when it comes to rewards.
        if ( !actor.isAlly ) {
            ++run.kills;
            ++combo;
            comboTurns = isRealTime ? realTimeComboDuration : comboDuration;
            run.bestCombo = std::max( run.bestCombo, combo );

            if ( combo >= 2 ) {
                Event comboEvent;
                comboEvent.type = EventType::COMBO;
                comboEvent.to = actor.pos;
                comboEvent.value = combo;
                addEvent( std::move( comboEvent ) );
            }

            if ( info != nullptr && info->gold > 0 ) {
                addGold( info->gold * ( actor.isElite ? 3 : 1 ) + std::min( combo / 3, 5 ), actor.pos );
            }

            if ( actor.isBoss ) {
                addPickup( { PickupType::HEART, actor.pos, 5, 0, 0, 0, 0 } );
                addPickup( { PickupType::OIL, actor.pos, 60, 0, 0, 0, 0 } );
            }
            else if ( actor.isElite ) {
                // There is always a reward.
                if ( chance( 12 ) ) {
                    addPickup( { PickupType::CHEST, actor.pos, 0, 0, 0, 0, 0 } );
                }
                else if ( chance( 50 ) ) {
                    addPickup( { PickupType::HEART, actor.pos, 3, 0, 0, 0, 0 } );
                }
                else {
                    addPickup( { PickupType::CONSUMABLE, actor.pos, random( 0, static_cast<int32_t>( Consumable::COUNT ) - 1 ), 0, 0, 0, 0 } );
                }
            }
            else if ( chance( 6 ) ) {
                addPickup( { PickupType::HEART, actor.pos, 2, 0, 0, 0, 0 } );
            }
            else if ( chance( 5 ) ) {
                addPickup( { PickupType::OIL, actor.pos, 25, 0, 0, 0, 0 } );
            }
            else if ( chance( 3 ) ) {
                addPickup( { PickupType::CONSUMABLE, actor.pos, random( 0, static_cast<int32_t>( Consumable::COUNT ) - 1 ), 0, 0, 0, 0 } );
            }

            const HeroInfo & heroInfo = getHero( heroType );
            if ( heroInfo.onKill != nullptr && hero.isAlive() ) {
                heroInfo.onKill( *this, actor );
            }

            if ( damage.depth < maxChainDepth ) {
                for ( size_t i = 0; i < items.size() && hero.isAlive(); ++i ) {
                    const ItemInfo & item = getItem( items[i].itemId );
                    if ( item.onKill != nullptr ) {
                        item.onKill( *this, items[i], actor, damage );
                    }
                }
            }
        }

        if ( info != nullptr && info->onDeath != nullptr ) {
            info->onDeath( *this, actor );
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Effects

    void World::_breakWall( const Pos & pos )
    {
        Cell & cell = floor.at( pos );
        if ( cell.type != TileType::CRACKED_WALL ) {
            return;
        }

        cell.type = TileType::DOORWAY;

        Event event;
        event.type = EventType::WALL_BROKEN;
        event.to = pos;
        addEvent( std::move( event ) );
    }

    void World::explode( const Pos & center, const int32_t radius, const Damage & damage, const bool isHeroHurt )
    {
        std::vector<Pos> tiles;
        std::vector<Pos> walls;

        for ( int32_t y = center.y - radius; y <= center.y + radius; ++y ) {
            for ( int32_t x = center.x - radius; x <= center.x + radius; ++x ) {
                const Pos pos{ x, y };
                if ( floor.at( pos ).type == TileType::CRACKED_WALL ) {
                    walls.push_back( pos );
                }
                else if ( !isOpaque( pos ) && hasLineOfSight( center, pos ) ) {
                    tiles.push_back( pos );
                }
            }
        }

        Event event;
        event.type = EventType::EXPLOSION;
        event.to = center;
        event.value = radius;
        event.element = damage.element;
        event.tiles = tiles;
        addEvent( std::move( event ) );

        for ( const Pos & pos : walls ) {
            _breakWall( pos );
        }

        for ( const Pos & pos : tiles ) {
            igniteKeg( *this, pos, 2 );
        }

        // Killed enemies stay in the list until the end of the turn, so the pointers are always valid.
        std::vector<Actor *> targets;
        for ( const Pos & pos : tiles ) {
            Actor * actor = getActorAt( pos );
            if ( actor != nullptr && ( isHeroHurt || isHostile( *actor ) ) ) {
                targets.push_back( actor );
            }
        }

        for ( Actor * actor : targets ) {
            Damage individual = damage;
            individual.direction = actor->pos == center ? Pos{} : getDirection( center, actor->pos );
            if ( actor->id == heroId ) {
                individual.amount = std::max( 1, damage.amount / 2 );
                individual.sourceId = damage.sourceId == heroId ? 0 : damage.sourceId;
            }

            hurt( *actor, individual );
        }
    }

    void World::chainLightning( const Pos & from, const int32_t jumps, const Damage & damage )
    {
        std::vector<Actor *> targets;

        Event event;
        event.type = EventType::LIGHTNING;
        event.from = from;
        event.element = Element::LIGHTNING;
        event.tiles.push_back( from );

        Pos current = from;
        int32_t jumpsLeft = jumps;

        while ( jumpsLeft > 0 && targets.size() < 24 ) {
            const bool isInWater = floor.at( current ).type == TileType::WATER;

            Actor * best = nullptr;
            int32_t bestDistance = std::numeric_limits<int32_t>::max();

            for ( Actor * enemy : getEnemiesAround( current, isInWater ? 6 : 4 ) ) {
                const int32_t distance = getDistance( current, enemy->pos );
                if ( enemy->pos != from && distance < bestDistance && std::find( targets.begin(), targets.end(), enemy ) == targets.end() ) {
                    best = enemy;
                    bestDistance = distance;
                }
            }

            if ( best == nullptr ) {
                break;
            }

            targets.push_back( best );
            event.tiles.push_back( best->pos );
            current = best->pos;

            // Water conducts lightning for free.
            if ( floor.at( current ).type != TileType::WATER ) {
                --jumpsLeft;
            }
        }

        if ( targets.empty() ) {
            return;
        }

        event.to = current;
        addEvent( std::move( event ) );

        Pos previous = from;
        for ( Actor * target : targets ) {
            Damage individual = damage;
            individual.element = Element::LIGHTNING;
            individual.direction = getDirection( previous, target->pos );
            previous = target->pos;

            hurt( *target, individual );
        }
    }

    void World::push( Actor & target, const Pos & direction, const int32_t distance, const int32_t depthOfChain )
    {
        if ( !target.isAlive() || target.isHeavy || distance <= 0 || direction == Pos{} ) {
            return;
        }

        const bool isHero = target.id == heroId;
        const Pos from = target.pos;

        Actor * obstacle = nullptr;
        bool isWallHit = false;
        bool isFalling = false;

        for ( int32_t i = 0; i < distance; ++i ) {
            const Pos next = target.pos + direction;
            const TileType type = floor.at( next ).type;

            if ( isSolid( type ) || ( type == TileType::STAIRS && !isHero ) ) {
                isWallHit = true;
                _breakWall( next );
                break;
            }

            if ( type == TileType::OBJECT ) {
                isWallHit = true;
                igniteKeg( *this, next, 2 );
                break;
            }

            obstacle = getActorAt( next );
            if ( obstacle != nullptr ) {
                break;
            }
            if ( std::any_of( _newEnemies.begin(), _newEnemies.end(), [&next]( const Actor & enemy ) { return enemy.pos == next; } ) ) {
                break;
            }

            target.pos = next;

            if ( type == TileType::CHASM && !target.isFlying && !( isHero && stats.isFlying ) ) {
                isFalling = true;
                break;
            }
        }

        if ( target.pos != from ) {
            Event event;
            event.type = EventType::MOVE;
            event.actorId = target.id;
            event.from = from;
            event.to = target.pos;
            event.value = 2;
            addEvent( std::move( event ) );
        }

        // The attack that was prepared is not possible from another place.
        if ( !isHero ) {
            target.intent = {};
        }

        Damage damage;
        damage.sourceId = isHero ? 0 : heroId;
        damage.direction = direction;
        damage.depth = depthOfChain + 1;

        if ( isFalling ) {
            if ( isHero ) {
                _fallDamage = 2;
                _isStairsReached = true;
            }
            else {
                addFloatingText( target.pos, _( "Falls!" ) );
                damage.amount = 99;
                hurt( target, damage );
            }
            return;
        }

        if ( isWallHit || obstacle != nullptr ) {
            damage.amount = 1;

            Event event;
            event.type = EventType::SHAKE;
            event.to = target.pos;
            event.value = 1;
            addEvent( std::move( event ) );

            hurt( target, damage );
            if ( !isHero ) {
                addStatus( target, Status::STUN, 1 );
            }

            if ( obstacle != nullptr && obstacle->id != heroId ) {
                hurt( *obstacle, damage );
            }
        }
    }

    void World::addShot( Shot shot, const Pos & direction, const int32_t speed )
    {
        const double x = direction.x;
        const double y = direction.y;
        const double length = std::sqrt( x * x + y * y );
        if ( length < 1 ) {
            return;
        }

        shot.id = ++_lastShotId;
        shot.speed = { static_cast<int32_t>( std::lround( x * speed / length ) ), static_cast<int32_t>( std::lround( y * speed / length ) ) };
        shots.push_back( shot );
    }

    bool World::_moveShot( Shot & shot, const Pos & way )
    {
        // The body of the hero is a bit narrower than a tile, so there is a place to slip through.
        constexpr int32_t heroSize{ 125 };

        shot.place = shot.place + way;

        const Pos tile = getShotTile( shot.place );
        if ( !floor.isInside( tile ) || isOpaque( tile ) ) {
            return true;
        }

        Actor * target = nullptr;
        if ( !shot.isFriendly && getRange( getHeroPlace(), shot.place ) <= heroSize + shot.radius && safeTicks == 0 && hero.isAlive() ) {
            target = &hero;
        }
        else {
            Actor * other = getActorAt( tile );
            if ( other != nullptr && other->id != heroId && isHostile( *other ) == shot.isFriendly
                 && getRange( getTileCenter( tile ), shot.place ) <= shotTileSize / 3 ) {
                target = other;
            }
        }

        if ( target == nullptr ) {
            return false;
        }

        Damage damage;
        damage.amount = shot.damage;
        damage.element = shot.element;
        damage.sourceId = shot.sourceId;
        damage.direction = getDirection( {}, shot.speed );

        const bool isHurt = hurt( *target, damage ) > 0;
        if ( !isHurt || !target->isAlive() ) {
            return true;
        }

        if ( shot.status != Status::COUNT ) {
            addStatus( *target, shot.status, shot.statusTurns );
        }

        const Pos direction = shot.push > 0 ? damage.direction : damage.direction * -1;
        for ( int32_t i = std::abs( shot.push ); i > 0; --i ) {
            // There must not be any additional damage.
            const Pos next = target->pos + direction;
            if ( isFree( next, *target ) && floor.at( next ).type == TileType::FLOOR ) {
                push( *target, direction, 1, maxChainDepth );
            }
        }

        return true;
    }

    void World::_moveShots()
    {
        nextStep();

        constexpr int32_t partCount{ 3 };

        std::vector<Shot> pieces;
        for ( Shot & shot : shots ) {
            bool isOver = --shot.life <= 0;
            for ( int32_t i = 0; i < partCount && !isOver && state == RunState::PLAYING; ++i ) {
                const Pos before = shot.place;
                isOver = _moveShot( shot, { shot.speed.x * ( i + 1 ) / partCount - shot.speed.x * i / partCount,
                                            shot.speed.y * ( i + 1 ) / partCount - shot.speed.y * i / partCount } );
                if ( !isOver ) {
                    continue;
                }

                const Pos tile = getShotTile( shot.place );
                if ( shot.splinters > 0 && ( !floor.isInside( tile ) || isOpaque( tile ) ) ) {
                    shot.place = before;
                    pieces.push_back( shot );
                }
            }
            if ( isOver ) {
                shot.life = 0;
            }
        }

        shots.erase( std::remove_if( shots.begin(), shots.end(), []( const Shot & shot ) { return shot.life <= 0; } ), shots.end() );

        for ( Shot & piece : pieces ) {
            const int32_t count = std::min( piece.splinters, static_cast<int32_t>( directions8.size() ) );
            const Pos speed = piece.speed;

            piece.splinters = 0;
            piece.push = 0;
            piece.damage = std::max( 1, piece.damage / 2 );
            piece.radius = piece.radius * 2 / 3;
            piece.life = 14;
            for ( int32_t i = 0; i < count; ++i ) {
                addShot( piece, directions8[static_cast<size_t>( i ) * directions8.size() / static_cast<size_t>( count )],
                         std::max( std::abs( speed.x ), std::abs( speed.y ) ) );
            }
        }
    }

    void World::addFire( const Pos & pos, const int32_t turns )
    {
        Cell & cell = floor.at( pos );
        if ( cell.type != TileType::FLOOR && cell.type != TileType::DOORWAY && cell.type != TileType::SPIKES ) {
            return;
        }

        cell.ice = 0;
        cell.fire = static_cast<uint8_t>( std::max<int32_t>( std::min( turns, 50 ), cell.fire ) );
    }

    void World::addPoison( const Pos & pos, const int32_t turns )
    {
        Cell & cell = floor.at( pos );
        if ( !isSolid( cell.type ) && cell.type != TileType::CHASM && cell.type != TileType::STAIRS ) {
            cell.poison = static_cast<uint8_t>( std::max<int32_t>( std::min( turns, 50 ), cell.poison ) );
        }
    }

    bool World::moveActor( Actor & actor, const Pos & to, const int32_t moveKind /* = 0 */ )
    {
        if ( actor.pos == to || !isFree( to, actor ) ) {
            return false;
        }

        Event event;
        event.type = EventType::MOVE;
        event.actorId = actor.id;
        event.from = actor.pos;
        event.to = to;
        event.value = moveKind;
        addEvent( std::move( event ) );

        actor.facing = getDirection( actor.pos, to );
        actor.pos = to;

        return true;
    }

    void World::teleport( Actor & actor, const Pos & to )
    {
        moveActor( actor, to, 3 );
    }

    void World::spawnEnemy( const int32_t kind, const Pos & pos, const bool isAlly /* = false */, const int32_t health /* = 0 */ )
    {
        if ( enemies.size() + _newEnemies.size() > 80 ) {
            return;
        }

        Actor actor = makeEnemy( kind, depth );
        actor.isAlly = isAlly;
        actor.isAwake = true;
        actor.delay = getTicks( 400 );
        if ( isRealTime && !isAlly ) {
            hardenEnemy( actor, depth );
        }
        if ( health > 0 ) {
            actor.hp = health;
            actor.maxHp = health;
        }

        // The closest free tile.
        for ( int32_t range = 0; range <= 3; ++range ) {
            std::vector<Pos> places;
            for ( int32_t y = pos.y - range; y <= pos.y + range; ++y ) {
                for ( int32_t x = pos.x - range; x <= pos.x + range; ++x ) {
                    const Pos place{ x, y };
                    if ( getRange( pos, place ) == range && !isOpaque( place ) && floor.at( place ).type != TileType::CHASM && isFree( place, actor )
                         && hasLineOfSight( pos, place ) ) {
                        places.push_back( place );
                    }
                }
            }

            if ( !places.empty() ) {
                actor.id = ++_lastActorId;
                actor.pos = places[static_cast<size_t>( random( 0, static_cast<int32_t>( places.size() ) - 1 ) )];

                Event event;
                event.type = EventType::SPAWN;
                event.actorId = actor.id;
                event.monsterId = actor.monsterId;
                event.to = actor.pos;
                event.flag = isAlly;
                addEvent( std::move( event ) );

                _newEnemies.emplace_back( std::move( actor ) );
                return;
            }
        }
    }

    void World::addEnemy( Actor actor )
    {
        actor.id = ++_lastActorId;

        Event event;
        event.type = EventType::SPAWN;
        event.actorId = actor.id;
        event.monsterId = actor.monsterId;
        event.to = actor.pos;
        event.flag = actor.isAlly;
        addEvent( std::move( event ) );

        _newEnemies.emplace_back( std::move( actor ) );
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Property

    void World::addPickup( Pickup pickup )
    {
        const auto isSuitable = [this]( const Pos & pos ) {
            const TileType type = floor.at( pos ).type;
            return ( type == TileType::FLOOR || type == TileType::DOORWAY )
                   && std::none_of( floor.pickups.begin(), floor.pickups.end(), [&pos]( const Pickup & other ) { return other.pos == pos; } );
        };

        const Pos center = pickup.pos;

        for ( int32_t range = 0; range <= 5; ++range ) {
            for ( int32_t y = center.y - range; y <= center.y + range; ++y ) {
                for ( int32_t x = center.x - range; x <= center.x + range; ++x ) {
                    const Pos pos{ x, y };
                    if ( getRange( center, pos ) == range && isSuitable( pos ) && hasLineOfSight( center, pos ) ) {
                        pickup.pos = pos;
                        floor.pickups.emplace_back( pickup );
                        return;
                    }
                }
            }
        }

        // It must not be lost if there is no place at all.
        pickup.pos = hero.pos;
        floor.pickups.emplace_back( pickup );
    }

    void World::addGold( const int32_t amount, const Pos & pos )
    {
        const int32_t total = amount * std::max( 0, 100 + stats.goldBonus ) / 100;
        if ( total <= 0 ) {
            return;
        }

        gold += total;
        run.goldCollected += total;

        Event event;
        event.type = EventType::PICKUP;
        event.actorId = heroId;
        event.from = pos;
        event.to = pos;
        event.value = static_cast<int32_t>( PickupType::GOLD );
        event.text = std::to_string( total );
        addEvent( std::move( event ) );
    }

    void World::addTorch( const int32_t amount )
    {
        const bool wasBurning = torch > 0;
        torch = std::clamp( torch + amount, 0, maxTorch );

        if ( wasBurning != ( torch > 0 ) ) {
            Event event;
            event.type = EventType::TORCH;
            event.to = hero.pos;
            event.flag = torch > 0;
            addEvent( std::move( event ) );
        }
    }

    void World::addItem( const int32_t itemId )
    {
        if ( items.size() >= items.capacity() ) {
            return;
        }

        items.push_back( { itemId, 0, hero.pos } );
        updateStats();

        Event event;
        event.type = EventType::PICKUP;
        event.actorId = heroId;
        event.from = hero.pos;
        event.to = hero.pos;
        event.value = static_cast<int32_t>( PickupType::ARTIFACT );
        event.itemId = itemId;
        addEvent( std::move( event ) );

        const ItemInfo & info = getItem( itemId );
        if ( info.onPickup != nullptr ) {
            info.onPickup( *this, items.back() );
        }

        if ( info.family != Family::NONE && !info.isTransformation && countFamily( *this, info.family ) >= transformationSize ) {
            const int32_t transformationId = getTransformation( info.family );
            if ( transformationId > 0 && !hasItem( transformationId ) ) {
                addItem( transformationId );
            }
        }

        if ( const int32_t combinationId = getNextCombination( *this, itemId ); combinationId > 0 ) {
            addItem( combinationId );
        }
    }

    bool World::hasItem( const int32_t itemId ) const
    {
        return std::any_of( items.begin(), items.end(), [itemId]( const OwnedItem & item ) { return item.itemId == itemId; } );
    }

    void World::updateStats()
    {
        const HeroInfo & info = getHero( heroType );
        assert( !info.monsterIds.empty() );

        stats = info.stats;

        // The hero becomes a stronger creature after every boss.
        const int32_t evolution = std::min( ( depth - 1 ) / 2, static_cast<int32_t>( info.monsterIds.size() ) - 1 );
        stats.maxHp += evolution * 2;
        stats.damage += evolution;
        hero.monsterId = info.monsterIds[static_cast<size_t>( evolution )];

        for ( const OwnedItem & item : items ) {
            const ItemInfo & itemInfo = getItem( item.itemId );
            if ( itemInfo.updateStats != nullptr ) {
                itemInfo.updateStats( stats, *this );
            }
        }

        if ( stats.monsterId > 0 ) {
            hero.monsterId = stats.monsterId;
        }

        stats.maxHp = std::max( 1, stats.maxHp - sacrificedHealth );
        stats.damage = std::max( 1, stats.damage + bonusDamage );
        stats.reach = std::max( 1, stats.reach );
        stats.torchTurns = std::max( 1, stats.torchTurns );
        stats.abilityCooldown = std::max( 2, stats.abilityCooldown );

        if ( hero.isAlive() && stats.maxHp > hero.maxHp ) {
            hero.hp += stats.maxHp - hero.maxHp;
        }

        hero.maxHp = stats.maxHp;
        hero.hp = std::min( hero.hp, hero.maxHp );
        hero.damage = stats.damage;
        hero.isFlying = stats.isFlying;
    }

    void World::_openChest( const Pos & pos )
    {
        const auto it = std::find_if( floor.pickups.begin(), floor.pickups.end(),
                                      [&pos]( const Pickup & pickup ) { return pickup.pos == pos && pickup.type == PickupType::CHEST; } );
        assert( it != floor.pickups.end() );

        const bool isGood = it->value == 1;
        const bool isCursed = it->value == 2;
        floor.pickups.erase( it );

        addGold( random( 8, 14 ) + depth * 2, pos );

        if ( isCursed ) {
            wakeEverybody( *this, pos );
            return;
        }

        if ( isGood || chance( 4 + stats.luck / 3 ) ) {
            const int32_t itemId = getRandomItem( *this, isGood && chance( 25 + stats.luck ) ? Rarity::RARE : Rarity::COMMON );
            if ( itemId > 0 ) {
                addPickup( { PickupType::ARTIFACT, pos, 0, itemId, 0, 0, 0 } );
            }
        }

        if ( isGood || chance( 60 ) ) {
            const int32_t kind = random( 0, 4 );
            if ( kind == 3 ) {
                addPickup( { PickupType::HEART, pos, 3, 0, 0, 0, 0 } );
            }
            else if ( kind == 4 ) {
                addPickup( { PickupType::OIL, pos, 40, 0, 0, 0, 0 } );
            }
            else {
                addPickup( { PickupType::CONSUMABLE, pos, kind, 0, 0, 0, 0 } );
            }
        }
    }

    void World::_collectPickups()
    {
        const auto it = std::find_if( floor.pickups.begin(), floor.pickups.end(), [this]( const Pickup & pickup ) { return pickup.pos == hero.pos; } );
        if ( it == floor.pickups.end() ) {
            return;
        }

        const Pickup pickup = *it;

        // Do not waste useful things.
        if ( ( pickup.type == PickupType::HEART && hero.hp >= hero.maxHp ) || ( pickup.type == PickupType::OIL && torch > maxTorch - 10 )
             || ( pickup.type == PickupType::CONSUMABLE && consumables[static_cast<size_t>( pickup.value )] >= maxConsumables ) ) {
            addFloatingText( hero.pos, _( "Not needed now" ) );
            return;
        }

        if ( pickup.healthPrice > 0 && hero.maxHp <= pickup.healthPrice ) {
            addFloatingText( hero.pos, _( "Not enough health" ) );
            return;
        }

        const int32_t price = getPrice( pickup );
        if ( price > gold ) {
            bool isPaid = false;
            for ( size_t i = 0; i < items.size() && !isPaid; ++i ) {
                const ItemInfo & info = getItem( items[i].itemId );
                isPaid = info.onPoor != nullptr && info.onPoor( *this, items[i], price - gold );
            }

            if ( !isPaid ) {
                addFloatingText( hero.pos, _( "Not enough gold" ) );
                return;
            }
        }

        gold = std::max( 0, gold - price );

        if ( pickup.healthPrice > 0 ) {
            sacrificedHealth += pickup.healthPrice;
            updateStats();
        }

        if ( pickup.type == PickupType::CHEST ) {
            Event event;
            event.type = EventType::PICKUP;
            event.actorId = heroId;
            event.from = hero.pos;
            event.to = hero.pos;
            event.value = static_cast<int32_t>( pickup.type );
            addEvent( std::move( event ) );

            _openChest( hero.pos );
            return;
        }

        const int32_t group = pickup.group;
        const Pos pos = pickup.pos;
        floor.pickups.erase( std::remove_if( floor.pickups.begin(), floor.pickups.end(),
                                             [group, &pos]( const Pickup & other ) { return other.pos == pos || ( group != 0 && other.group == group ); } ),
                             floor.pickups.end() );

        if ( pickup.type == PickupType::GOLD ) {
            addGold( pickup.value, hero.pos );
            return;
        }

        if ( pickup.type == PickupType::ARTIFACT ) {
            addItem( pickup.itemId );
            startTrial( *this );
            return;
        }

        Event event;
        event.type = EventType::PICKUP;
        event.actorId = heroId;
        event.from = hero.pos;
        event.to = hero.pos;
        event.value = static_cast<int32_t>( pickup.type );
        event.itemId = pickup.type == PickupType::CONSUMABLE ? pickup.value : 0;
        addEvent( std::move( event ) );

        switch ( pickup.type ) {
        case PickupType::HEART:
            heal( hero, pickup.value );
            break;
        case PickupType::OIL:
            addTorch( pickup.value );
            break;
        case PickupType::KEY:
            ++keys;
            break;
        case PickupType::CONSUMABLE:
            ++consumables[static_cast<size_t>( pickup.value )];
            break;
        default:
            assert( 0 );
            break;
        }
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Attacks

    Attack World::makeAttack( const Pos & direction )
    {
        Attack attack;
        attack.direction = direction;
        attack.damage = stats.damage + ( combo >= 5 ? 1 : 0 ) + ( combo >= 12 ? 1 : 0 );
        attack.criticalChance = stats.criticalChance;
        attack.reach = stats.reach;
        attack.shootingRange = stats.shootingRange;

        const HeroInfo & info = getHero( heroType );
        if ( info.onAttack != nullptr ) {
            info.onAttack( *this, attack );
        }

        for ( size_t i = 0; i < items.size(); ++i ) {
            const ItemInfo & item = getItem( items[i].itemId );
            if ( item.onAttack != nullptr ) {
                item.onAttack( *this, items[i], attack );
            }
        }

        for ( size_t i = 0; i < items.size(); ++i ) {
            const ItemInfo & item = getItem( items[i].itemId );
            if ( item.onAttackReady != nullptr ) {
                item.onAttackReady( *this, items[i], attack );
            }
        }

        return attack;
    }

    void World::_hitTarget( Actor & target, const Attack & attack, const Pos & direction )
    {
        if ( !target.isAlive() ) {
            return;
        }

        Damage damage;
        damage.amount = std::max( 1, attack.damage );
        damage.element = attack.element;
        damage.sourceId = heroId;
        damage.direction = direction;
        damage.isCritical = chance( attack.criticalChance );
        damage.depth = attack.depth;

        if ( damage.isCritical ) {
            damage.amount *= 2;
        }

        hurt( target, damage );

        switch ( attack.element ) {
        case Element::FIRE:
            addStatus( target, Status::BURNING, 3 );
            break;
        case Element::ICE:
            if ( chance( 35 ) ) {
                addStatus( target, Status::FROZEN, 2 );
            }
            break;
        case Element::POISON:
            addStatus( target, Status::POISON, 4 );
            break;
        default:
            break;
        }

        for ( const auto & status : attack.statuses ) {
            addStatus( target, status.first, status.second );
        }

        push( target, direction, attack.push, attack.depth );
    }

    void World::_strike( const Attack & attack, const Pos & direction )
    {
        std::vector<Actor *> targets;
        const auto addTarget = [&targets]( Actor * actor ) {
            if ( actor != nullptr && actor->isAlive() && isHostile( *actor ) && std::find( targets.begin(), targets.end(), actor ) == targets.end() ) {
                targets.push_back( actor );
            }
        };

        const Pos start = hero.pos;
        const bool isAimed = _struckId != 0 && direction == attack.direction;
        const size_t piercedTargets = static_cast<size_t>( std::max( attack.pierce, 0 ) );

        if ( isAimed ) {
            addTarget( getActorById( _struckId ) );
        }

        if ( isAimed && attack.shootingRange > 0 ) {
            // The shot has already been there. It can fly further.
            if ( !targets.empty() && attack.pierce > 0 ) {
                const Pos first = targets.front()->pos;
                Pos pos = first;
                Pos last = first;
                for ( int32_t i = 0; i < attack.shootingRange && targets.size() <= piercedTargets; ++i ) {
                    pos = pos + direction;
                    if ( isOpaque( pos ) ) {
                        break;
                    }

                    last = pos;
                    addTarget( getActorAt( pos ) );
                }

                if ( targets.size() > 1 ) {
                    Event event;
                    event.type = EventType::PROJECTILE;
                    event.actorId = heroId;
                    event.from = first;
                    event.to = last;
                    event.element = attack.element;
                    event.value = static_cast<int32_t>( getProjectile( attack.element, heroType ) );
                    addEvent( std::move( event ) );
                }
            }
        }
        else if ( attack.shootingRange > 0 ) {
            Pos pos = start;
            Pos last = start;
            for ( int32_t i = 0; i < attack.shootingRange; ++i ) {
                pos = pos + direction;
                if ( isOpaque( pos ) ) {
                    break;
                }

                last = pos;
                addTarget( getActorAt( pos ) );
                if ( static_cast<int32_t>( targets.size() ) > attack.pierce ) {
                    break;
                }
            }

            Event event;
            event.type = EventType::PROJECTILE;
            event.actorId = heroId;
            event.from = start;
            event.to = last;
            event.element = attack.element;
            event.value = static_cast<int32_t>( getProjectile( attack.element, heroType ) );
            addEvent( std::move( event ) );
        }
        else {
            Pos pos = start;
            for ( int32_t i = 0; i < std::max( 1, attack.reach ); ++i ) {
                pos = pos + direction;
                if ( isOpaque( pos ) ) {
                    break;
                }

                addTarget( getActorAt( pos ) );
            }
        }

        const Actor * mainTarget = targets.empty() ? nullptr : targets.front();

        if ( attack.isSweeping ) {
            // Neighbours of the tile in front of the hero, or of the target for shooters.
            const Pos center = ( attack.shootingRange > 0 && mainTarget != nullptr ) ? mainTarget->pos : start + direction;
            const Pos side{ direction.y, direction.x };
            for ( const Pos & pos : { center + side, center - side } ) {
                if ( !isOpaque( pos ) ) {
                    addTarget( getActorAt( pos ) );
                }
            }
        }

        if ( attack.isWhirlwind ) {
            for ( const Pos & around : directions8 ) {
                addTarget( getActorAt( start + around ) );
            }
        }

        const Pos explosionPos = mainTarget != nullptr ? mainTarget->pos : start + direction;

        // Bounces look for others who were not hit yet.
        Pos bouncePos = targets.empty() ? start : targets.back()->pos;
        const size_t directTargets = targets.size();

        if ( !targets.empty() ) {
            for ( int32_t i = 0; i < attack.bounces; ++i ) {
                Actor * next = nullptr;
                for ( Actor * enemy : getEnemiesAround( bouncePos, 4 ) ) {
                    if ( std::find( targets.begin(), targets.end(), enemy ) == targets.end()
                         && ( next == nullptr || getDistance( bouncePos, enemy->pos ) < getDistance( bouncePos, next->pos ) ) ) {
                        next = enemy;
                    }
                }

                if ( next == nullptr ) {
                    break;
                }

                targets.push_back( next );
                bouncePos = next->pos;
            }
        }

        Pos previous = start;
        for ( size_t i = 0; i < targets.size() && state == RunState::PLAYING; ++i ) {
            Actor & target = *targets[i];
            const Pos targetPos = target.pos;

            if ( i >= directTargets ) {
                nextStep();

                Event event;
                event.type = EventType::PROJECTILE;
                event.actorId = heroId;
                event.from = previous;
                event.to = targetPos;
                event.element = attack.element;
                event.value = static_cast<int32_t>( getProjectile( attack.element, heroType ) );
                addEvent( std::move( event ) );
            }

            Pos blow = direction;
            if ( i >= directTargets ) {
                blow = getDirection( previous, targetPos );
            }
            else if ( attack.isWhirlwind && targetPos != start + direction ) {
                blow = targetPos - start;
                blow = { std::clamp( blow.x, -1, 1 ), std::clamp( blow.y, -1, 1 ) };
            }

            previous = targetPos;
            _hitTarget( target, attack, blow );
        }

        if ( attack.explosionRadius > 0 && !targets.empty() && attack.depth < maxChainDepth ) {
            nextStep();

            Damage damage;
            damage.amount = std::max( 1, attack.damage );
            damage.element = attack.element == Element::PHYSICAL ? Element::FIRE : attack.element;
            damage.sourceId = heroId;
            damage.depth = attack.depth + 1;
            explode( explosionPos, attack.explosionRadius, damage, false );
        }
    }

    void World::attack( Attack attack )
    {
        if ( attack.depth >= maxChainDepth || state != RunState::PLAYING ) {
            return;
        }

        attackElement = attack.element;

        const int32_t repeats = std::clamp( attack.repeats, 0, 8 );

        for ( int32_t i = 0; i <= repeats && state == RunState::PLAYING; ++i ) {
            if ( i > 0 ) {
                nextStep();
            }

            // The player has already seen the swing of the chosen blow.
            if ( _struckId == 0 ) {
                Event event;
                event.type = EventType::ATTACK;
                event.actorId = heroId;
                event.from = hero.pos;
                event.to = hero.pos + attack.direction;
                event.element = attack.element;
                event.flag = attack.shootingRange > 0;
                addEvent( std::move( event ) );
            }

            _strike( attack, attack.direction );

            for ( const Pos & direction : attack.extraDirections ) {
                if ( direction != Pos{} ) {
                    _strike( attack, direction );
                }
            }
        }

        if ( attack.depth > 0 ) {
            return;
        }

        nextStep();
        for ( size_t i = 0; i < items.size() && state == RunState::PLAYING; ++i ) {
            const ItemInfo & info = getItem( items[i].itemId );
            if ( info.onAttackDone != nullptr ) {
                info.onAttackDone( *this, items[i], attack );
            }
        }
    }

    bool World::_strikeAt( const Pos & direction, const Pos & target )
    {
        const Actor * enemy = getActorAt( target );
        if ( enemy == nullptr || enemy->id == heroId || !isHostile( *enemy ) || getDistance( {}, direction ) != 1 ) {
            return false;
        }

        hero.facing = direction;

        _struckId = enemy->id;
        attack( makeAttack( direction ) );
        _struckId = 0;
        return true;
    }

    // ------------------------------------------------------------------------------------------------------------------------------ Turn

    bool World::_dashHero( const Pos & direction )
    {
        if ( !isRealTime || dashCooldown > 0 || direction == Pos{} ) {
            return false;
        }

        // Walls and deep water are the only obstacles, so it is possible to escape through a crowd or over a hole in the floor.
        Pos to = hero.pos;
        int32_t distance = 0;
        for ( int32_t i = 1; i <= 3 && distance < 2; ++i ) {
            const Pos pos = hero.pos + direction * i;
            const bool isCorner = direction.x != 0 && direction.y != 0 && isOpaque( pos - Pos{ direction.x, 0 } ) && isOpaque( pos - Pos{ 0, direction.y } );
            const TileType type = isOpaque( pos ) ? TileType::WALL : floor.at( pos ).type;
            if ( type == TileType::WALL || isCorner || type == TileType::STAIRS || type == TileType::OBJECT
                 || ( type == TileType::WATER && !stats.isFlying && !hero.isFlying ) ) {
                break;
            }
            if ( isFree( pos, hero ) && ( type != TileType::CHASM || stats.isFlying || hero.isFlying ) ) {
                to = pos;
                distance = i;
            }
        }

        if ( distance == 0 || !moveActor( hero, to, 1 ) ) {
            return false;
        }

        dashCooldown = getDashPeriod();
        // It is over a moment after the landing.
        safeTicks = std::max( safeTicks, getTicks( 300 ) );
        ++_heroSteps;
        _collectPickups();
        return true;
    }

    bool World::_moveHero( const Pos & direction, const bool isWalking )
    {
        if ( getDistance( {}, direction ) != 1 ) {
            return false;
        }

        hero.facing = direction;

        const Pos target = hero.pos + direction;

        // Long weapons and shots work when an enemy is on the line.
        const Actor * enemy = findTarget( hero.pos, direction, isWalking ? 1 : std::max( { 1, stats.reach, stats.shootingRange } ), true );
        if ( enemy != nullptr && ( enemy->pos == target || floor.at( enemy->pos ).isVisible ) ) {
            attack( makeAttack( direction ) );
            return true;
        }

        Actor * ally = getActorAt( target );
        Cell & cell = floor.at( target );

        if ( ally != nullptr && ( isHostile( *ally ) || !isPassable( target, hero ) || !isPassable( hero.pos, *ally ) ) ) {
            // A ghost inside of a wall cannot be reached. Friends without wings do not change places with a hero who flies over a chasm.
            return false;
        }

        const auto isInRoom = [this]( const RoomType type ) {
            const int16_t roomId = floor.at( hero.pos ).room;
            return roomId >= 0 && floor.rooms[static_cast<size_t>( roomId )].type == type;
        };

        if ( ally != nullptr ) {
            // Friends give way.
            const Pos from = hero.pos;

            for ( Actor * actor : { &hero, ally } ) {
                Event event;
                event.type = EventType::MOVE;
                event.actorId = actor->id;
                event.from = actor->pos;
                event.to = actor == &hero ? target : from;
                addEvent( std::move( event ) );
            }

            hero.pos = target;
            ally->pos = from;
        }
        else if ( cell.torch == WallTorch::BURNING ) {
            if ( torch > maxTorch - 10 ) {
                addMessage( _( "Your torch is already bright." ) );
                return false;
            }

            cell.torch = WallTorch::BURNT_OUT;
            addFloatingText( hero.pos, _( "More light!" ) );
            addTorch( 40 );

            Event event;
            event.type = EventType::TORCH;
            event.to = target;
            event.flag = true;
            addEvent( std::move( event ) );
            return true;
        }
        else if ( cell.type == TileType::CRACKED_WALL && isInRoom( RoomType::SECRET ) ) {
            // Shadow steps and jumps can bring the hero into a closed room, but he always gets out of it.
            _breakWall( target );
            return true;
        }
        else if ( cell.type == TileType::LOCKED_DOOR ) {
            if ( isInRoom( RoomType::VAULT ) ) {
                // The bolt is on this side.
                ++keys;
            }

            if ( keys <= 0 ) {
                addMessage( _( "You need a key." ) );
                return false;
            }

            --keys;
            cell.type = TileType::DOORWAY;

            Event event;
            event.type = EventType::DOORS;
            event.to = target;
            event.tiles.push_back( target );
            addEvent( std::move( event ) );
            return true;
        }
        else if ( cell.type == TileType::CRACKED_WALL ) {
            addMessage( _( "This wall is cracked. A bomb could break it." ) );
            return false;
        }
        else if ( cell.type == TileType::OBJECT ) {
            return useFixture( *this, target );
        }
        else if ( cell.type == TileType::CHASM && !hero.isFlying ) {
            const bool isBossAlive = std::any_of( enemies.begin(), enemies.end(), []( const Actor & actor ) { return actor.isBoss && actor.isAlive(); } );
            if ( isBossAlive || getBossKind( depth ) >= 0 ) {
                addMessage( _( "There is no way down here." ) );
                return false;
            }

            if ( _jumpWarning != target ) {
                _jumpWarning = target;
                addMessage( _( "Press again to jump down to the next floor. It will hurt." ) );
                return false;
            }

            Event event;
            event.type = EventType::MOVE;
            event.actorId = heroId;
            event.from = hero.pos;
            event.to = target;
            event.value = 1;
            addEvent( std::move( event ) );

            hero.pos = target;
            _fallDamage = 2;
            _isStairsReached = true;
            return true;
        }
        else if ( !moveActor( hero, target ) ) {
            return false;
        }

        const Pos from = hero.pos - direction;

        ++_heroSteps;

        if ( floor.at( hero.pos ).type == TileType::STAIRS ) {
            _isStairsReached = true;
            return true;
        }

        for ( size_t i = 0; i < items.size() && hero.isAlive(); ++i ) {
            const ItemInfo & info = getItem( items[i].itemId );
            if ( info.onStep != nullptr ) {
                info.onStep( *this, items[i], from );
            }
        }

        _collectPickups();

        return true;
    }

    bool World::_useConsumable( const int32_t index )
    {
        if ( index < 0 || index >= static_cast<int32_t>( Consumable::COUNT ) || consumables[static_cast<size_t>( index )] <= 0 ) {
            return false;
        }

        switch ( static_cast<Consumable>( index ) ) {
        case Consumable::MERCURY:
            if ( hero.hp >= hero.maxHp && !hero.has( Status::POISON ) && !hero.has( Status::BURNING ) ) {
                addMessage( _( "You are healthy." ) );
                return false;
            }
            hero.statuses = {};
            heal( hero, 5 );
            break;
        case Consumable::SULFUR:
            bombs.push_back( { hero.pos, 3, 1, 4 + depth, false, { -1, -1 } } );
            break;
        case Consumable::CRYSTAL: {
            const std::vector<Actor *> targets = getVisibleEnemies();
            if ( targets.empty() ) {
                addMessage( _( "There is nobody to freeze." ) );
                return false;
            }

            Event event;
            event.type = EventType::EXPLOSION;
            event.to = hero.pos;
            event.element = Element::ICE;
            event.value = 3;
            addEvent( std::move( event ) );

            for ( Actor * enemy : targets ) {
                addStatus( *enemy, Status::FROZEN, 4 );
            }
            break;
        }
        default:
            return false;
        }

        --consumables[static_cast<size_t>( index )];
        return true;
    }

    bool World::_performHeroAction( const Action & action )
    {
        if ( action.type == ActionType::STRIKE ) {
            // The shot flies on even if the hero was stunned after it.
            return _strikeAt( action.direction, hero.pos + action.offset );
        }

        if ( hero.has( Status::STUN ) || hero.has( Status::FROZEN ) ) {
            // The turn is lost.
            return true;
        }

        switch ( action.type ) {
        case ActionType::MOVE:
            return _moveHero( action.direction, action.value == onlyWalk );
        case ActionType::WAIT:
            _collectPickups();
            return true;
        case ActionType::USE:
            return _useConsumable( action.value );
        case ActionType::DASH:
            return _dashHero( action.direction );
        case ActionType::ABILITY: {
            if ( abilityCooldown > 0 ) {
                return false;
            }

            const HeroInfo & info = getHero( heroType );
            if ( info.useAbility == nullptr ) {
                return false;
            }

            const size_t eventCount = _events.size();

            Event event;
            event.type = EventType::ABILITY;
            event.actorId = heroId;
            event.to = hero.pos;
            addEvent( std::move( event ) );

            if ( !info.useAbility( *this, action.direction == Pos{} ? hero.facing : action.direction ) ) {
                _events.resize( eventCount );
                addMessage( _( "The ability does not work here." ) );
                return false;
            }

            // The current turn is also counted.
            abilityCooldown = stats.abilityCooldown + 1;

            for ( size_t i = 0; i < items.size() && hero.isAlive(); ++i ) {
                const ItemInfo & item = getItem( items[i].itemId );
                if ( item.onAbility != nullptr ) {
                    item.onAbility( *this, items[i] );
                }
            }

            _collectPickups();
            return true;
        }
        default:
            assert( 0 );
            return false;
        }
    }

    bool World::act( const Action & action )
    {
        if ( state != RunState::PLAYING ) {
            return false;
        }

        _step = 0;

        if ( action.type == ActionType::CLOCK ) {
            isRealTime = true;
            for ( Actor & enemy : enemies ) {
                if ( !enemy.isAlly ) {
                    hardenEnemy( enemy, depth );
                }
            }
            return _runClock( action.direction );
        }
        isRealTime = action.isFree;

        const int32_t stepsBefore = _heroSteps;

        if ( !_performHeroAction( action ) ) {
            return false;
        }

        if ( action.type != ActionType::MOVE || _heroSteps != stepsBefore ) {
            _jumpWarning = { -1, -1 };
        }

        if ( _isStairsReached && state == RunState::PLAYING ) {
            _enterFloor( depth + 1 );
            return true;
        }

        nextStep();

        if ( action.isFree ) {
            _finishFreeAction( _heroSteps != stepsBefore );
            return true;
        }

        _applyTile( hero );
        _applyItemsOnTurn();

        bool isFreeStep = _heroSteps != stepsBefore && stats.freeStepPeriod > 0 && _heroSteps % stats.freeStepPeriod == 0;
        if ( action.type == ActionType::MOVE && _heroSteps == stepsBefore ) {
            _spareTime += stats.attackSpeed - 100;
            if ( _spareTime >= 100 ) {
                _spareTime -= 100;
                isFreeStep = true;
            }
        }

        if ( state == RunState::PLAYING && !isFreeStep ) {
            _moveEnemies();
        }

        // They could have stayed from the real time.
        shots.clear();

        _finishTurn();

        return true;
    }

    void World::_applyItemsOnTurn()
    {
        for ( size_t i = 0; i < items.size() && state == RunState::PLAYING; ++i ) {
            const ItemInfo & info = getItem( items[i].itemId );
            if ( info.onTurn != nullptr ) {
                info.onTurn( *this, items[i] );
            }
        }
    }

    bool World::_runClock( const Pos & heroShift )
    {
        _tick = ( _tick + 1 ) % clockGroupCount;
        const bool isLast = _tick == 0;

        std::rotate( _heroPlaces.rbegin(), _heroPlaces.rbegin() + 1, _heroPlaces.rend() );
        _heroPlaces.front() = getTileCenter( hero.pos ) + heroShift * ( shotTileSize / 3 );

        safeTicks = std::max( safeTicks - 1, 0 );
        dashCooldown = std::max( dashCooldown - 1, 0 );

        // Blades go up at the end of the turn and must hurt at the same moment.
        const bool isOnBlades = floor.at( hero.pos ).type == TileType::SPIKES && floor.at( hero.pos ).variant != 0;
        if ( isLast ) {
            if ( !isOnBlades ) {
                _applyTile( hero );
            }
            _applyItemsOnTurn();
        }

        if ( state == RunState::PLAYING ) {
            _moveShots();
        }
        if ( state == RunState::PLAYING ) {
            _moveEnemies();
        }

        if ( isLast ) {
            _finishTurn();
            if ( isOnBlades && state == RunState::PLAYING && areSpikesUp( hero.pos ) ) {
                nextStep();
                _applyTile( hero );
                _removeDead();
            }
            return true;
        }

        _removeDead();

        if ( _isStairsReached && state == RunState::PLAYING ) {
            _enterFloor( depth + 1 );
            return true;
        }

        updateVision();
        return true;
    }

    void World::_finishFreeAction( const bool isStep )
    {
        if ( isStep ) {
            _applyTile( hero );

            ++_freeSteps;
            if ( ( run.turns + _freeSteps ) % stats.torchTurns == 0 && torch > 0 ) {
                addTorch( -1 );
            }
        }

        _removeDead();

        if ( _isStairsReached && state == RunState::PLAYING ) {
            _enterFloor( depth + 1 );
            return;
        }

        if ( state == RunState::PLAYING ) {
            _updateRooms();
            _removeDead();
        }

        updateVision();
    }

    void World::_moveEnemies()
    {
        nextStep();

        const int32_t firstStep = _step;
        int32_t lastStep = _step;

        // New enemies are added to another list, so the references are valid.
        for ( size_t i = 0; i < enemies.size() && state == RunState::PLAYING; ++i ) {
            Actor & enemy = enemies[i];
            if ( !enemy.isAlive() || cheats.areEnemiesFrozen ) {
                continue;
            }
            if ( isRealTime && enemy.isAwake && !enemy.has( Status::STUN ) && !enemy.has( Status::FROZEN ) && --enemy.delay > 0 ) {
                continue;
            }

            // Everyone acts at the same time.
            _step = firstStep;

            if ( !enemy.isAwake ) {
                const int32_t range = std::min( enemySightRange, getLightRadius() + 1 );
                if ( getRange( enemy.pos, hero.pos ) > range || !hasLineOfSight( enemy.pos, hero.pos ) ) {
                    continue;
                }

                enemy.isAwake = true;
                enemy.facing = getDirection( enemy.pos, hero.pos );
            }

            if ( enemy.has( Status::STUN ) || enemy.has( Status::FROZEN ) ) {
                enemy.delay = 1;
                for ( const Status status : { Status::STUN, Status::FROZEN } ) {
                    if ( isRealTime && _tick != 0 ) {
                        // It is measured in turns.
                        break;
                    }
                    if ( enemy.has( status ) ) {
                        --enemy[status];
                    }
                }

                enemy.intent = {};
                enemy.intent.type = IntentType::IDLE;
                continue;
            }

            const EnemyInfo & info = getEnemy( enemy.kind );
            if ( info.act != nullptr ) {
                info.act( *this, enemy );
            }

            if ( !isRealTime ) {
                calmDown( enemy );
            }

            lastStep = std::max( lastStep, _step );
        }

        if ( isRealTime && _tick == 0 ) {
            for ( Actor & enemy : enemies ) {
                calmDown( enemy );
            }
        }

        _step = lastStep;
    }

    void World::_applyStatuses( Actor & actor )
    {
        if ( !actor.isAlive() ) {
            return;
        }

        if ( actor.has( Status::MARK ) ) {
            --actor[Status::MARK];
        }

        if ( actor.has( Status::BURNING ) ) {
            if ( floor.at( actor.pos ).type == TileType::WATER ) {
                actor[Status::BURNING] = 0;
            }
            else {
                --actor[Status::BURNING];

                Damage damage;
                damage.element = Element::FIRE;
                damage.depth = 2;
                hurt( actor, damage );
            }
        }

        if ( actor.isAlive() && actor.has( Status::POISON ) ) {
            --actor[Status::POISON];

            if ( actor[Status::POISON] % 2 == 0 ) {
                Damage damage;
                damage.element = Element::POISON;
                damage.depth = 2;
                hurt( actor, damage );
            }
        }
    }

    void World::_applyTile( Actor & actor )
    {
        if ( !actor.isAlive() || actor.isFlying ) {
            return;
        }

        const Cell & cell = floor.at( actor.pos );

        if ( cell.type == TileType::CRUMBLING ) {
            floor.at( actor.pos ).variant = 1;
        }

        const bool isHero = actor.id == heroId;
        if ( areSpikesUp( actor.pos ) && !( isHero && _spikesTurn == run.turns && _spikesPos == actor.pos ) ) {
            if ( isHero ) {
                _spikesTurn = run.turns;
                _spikesPos = actor.pos;
            }

            Damage damage;
            damage.amount = depth <= 4 ? 1 : 2;
            damage.depth = 2;
            hurt( actor, damage );
        }

        if ( cell.fire > 0 ) {
            addStatus( actor, Status::BURNING, 2 );
        }

        if ( cell.poison > 0 && !actor.has( Status::POISON ) ) {
            addStatus( actor, Status::POISON, 2 );
        }
    }

    void World::_updateTiles()
    {
        for ( Cell & cell : floor.cells ) {
            for ( uint8_t * timer : { &cell.fire, &cell.poison, &cell.ice } ) {
                if ( *timer > 0 && *timer != eternalFire ) {
                    --( *timer );
                }
            }
        }

        updateHazards( *this );
    }

    void World::_updateBombs()
    {
        for ( size_t i = 0; i < bombs.size(); ) {
            if ( --bombs[i].turns > 0 ) {
                ++i;
                continue;
            }

            const Bomb bomb = bombs[i];
            bombs.erase( bombs.begin() + static_cast<ptrdiff_t>( i ) );

            nextStep();

            Damage damage;
            damage.amount = bomb.damage;
            damage.element = Element::FIRE;
            damage.sourceId = heroId;
            damage.depth = 1;
            explode( bomb.pos, bomb.radius, damage, true );
        }
    }

    void World::_removeDead()
    {
        enemies.erase( std::remove_if( enemies.begin(), enemies.end(), []( const Actor & enemy ) { return !enemy.isAlive(); } ), enemies.end() );

        std::move( _newEnemies.begin(), _newEnemies.end(), std::back_inserter( enemies ) );
        _newEnemies.clear();
    }

    void World::_registerEnemies( const bool isNewFloor )
    {
        for ( Actor & enemy : enemies ) {
            if ( enemy.id != 0 ) {
                continue;
            }

            enemy.id = ++_lastActorId;

            if ( !enemy.isBoss && !enemy.isAlly && depth > 1 && chance( 6 + depth * 2 ) ) {
                makeElite( enemy );
            }

            // Everybody begins at a different moment.
            enemy.delay = random( 1, clockGroupCount );

            if ( !isNewFloor ) {
                enemy.isAwake = true;
                enemy.delay += getTicks( 400 );

                Event event;
                event.type = EventType::SPAWN;
                event.actorId = enemy.id;
                event.monsterId = enemy.monsterId;
                event.to = enemy.pos;
                addEvent( std::move( event ) );
            }
        }
    }

    void World::setDoors( const Room & room, const bool areClosed )
    {
        Event event;
        event.type = EventType::DOORS;
        event.flag = areClosed;

        for ( const Pos & pos : room.doors ) {
            Cell & cell = floor.at( pos );

            if ( areClosed && cell.type == TileType::DOORWAY ) {
                Actor * actor = getActorAt( pos );
                if ( actor != nullptr && actor->id != heroId ) {
                    // Nobody should be stuck in the bars.
                    Pos best = pos;
                    for ( int32_t y = room.y; y < room.y + room.height; ++y ) {
                        for ( int32_t x = room.x; x < room.x + room.width; ++x ) {
                            const Pos place{ x, y };
                            if ( isFree( place, *actor ) && ( best == pos || getDistance( pos, place ) < getDistance( pos, best ) ) ) {
                                best = place;
                            }
                        }
                    }
                    moveActor( *actor, best, 2 );
                }

                cell.type = TileType::CLOSED_BARS;
            }
            else if ( !areClosed && cell.type == TileType::CLOSED_BARS ) {
                cell.type = TileType::DOORWAY;
            }
            else {
                continue;
            }

            event.to = pos;
            event.tiles.push_back( pos );
        }

        if ( !event.tiles.empty() ) {
            addEvent( std::move( event ) );
        }
    }

    void World::_updateRooms()
    {
        for ( Room & room : floor.rooms ) {
            const bool isLocked
                = std::any_of( room.doors.begin(), room.doors.end(), [this]( const Pos & pos ) { return floor.at( pos ).type == TileType::CLOSED_BARS; } );
            // The neighbours have the same doors, but they did not close them.
            if ( isLocked && isLockingRoom( room.type ) && room.isEntered && !room.isCleared && !room.contains( hero.pos ) ) {
                // The hero has slipped out somehow. The way must not stay closed forever.
                setDoors( room, false );
                room.isEntered = false;
            }
        }

        const int16_t roomId = floor.at( hero.pos ).room;
        if ( roomId < 0 || roomId >= static_cast<int16_t>( floor.rooms.size() ) || floor.at( hero.pos ).type == TileType::DOORWAY ) {
            return;
        }

        Room & room = floor.rooms[static_cast<size_t>( roomId )];
        if ( !room.contains( hero.pos ) ) {
            return;
        }

        const bool isLocking = isLockingRoom( room.type );

        if ( !room.isEntered ) {
            room.isEntered = true;
            announceRoom( *this, room );

            if ( isLocking && !room.isCleared ) {
                setDoors( room, true );

                for ( Actor & enemy : enemies ) {
                    if ( room.contains( enemy.pos ) ) {
                        enemy.isAwake = true;

                        if ( enemy.isBoss ) {
                            Event event;
                            event.type = EventType::BOSS_APPEARED;
                            event.actorId = enemy.id;
                            event.monsterId = enemy.monsterId;
                            event.to = enemy.pos;
                            event.text = _( getEnemy( enemy.kind ).name );
                            addEvent( std::move( event ) );
                        }
                    }
                }
            }
        }

        if ( room.isCleared ) {
            return;
        }

        const bool isSomebodyLeft = std::any_of( enemies.begin(), enemies.end(), [this, &room, isLocking]( const Actor & enemy ) {
            // Those who hunt the hero outside of the room also count, except for closed rooms: nobody can enter them.
            return enemy.isAlive() && isHostile( enemy ) && ( room.contains( enemy.pos ) || ( !isLocking && enemy.isAwake && getRange( enemy.pos, hero.pos ) <= 6 ) );
        } );

        if ( isSomebodyLeft || room.trialTurns > 0 ) {
            return;
        }

        if ( room.wavesLeft > 0 ) {
            --room.wavesLeft;
            nextStep();
            spawnGroup( *this, room, 3 + depth * 2 );
            _registerEnemies( false );
            return;
        }

        room.isCleared = true;
        nextStep();

        if ( isLocking ) {
            setDoors( room, false );
        }

        const Pos center{ room.x + room.width / 2, room.y + room.height / 2 };

        Event event;
        event.type = EventType::ROOM_CLEARED;
        event.to = hero.pos;
        event.value = roomId;
        event.flag = isLocking;
        addEvent( std::move( event ) );

        // The hero can take only one of the trophies.
        const auto addTrophies = [this, &center]( const int32_t count, const Rarity rarity ) {
            constexpr int32_t trophyGroup{ 1000 };
            for ( int32_t i = 0; i < count; ++i ) {
                Pos place{ center.x + i * 2 - ( count - 1 ), center.y + 1 };
                if ( place == hero.pos ) {
                    // It must not appear under the hero: he would take it without a choice.
                    place.y += getActorAt( place + Pos{ 0, 1 } ) == nullptr && isFree( place + Pos{ 0, 1 }, hero ) ? 1 : -1;
                }

                const int32_t itemId = getRandomItem( *this, rarity );
                if ( itemId > 0 ) {
                    addPickup( { PickupType::ARTIFACT, place, 0, itemId, 0, 0, trophyGroup } );
                }
            }
        };

        if ( room.type == RoomType::ARENA ) {
            addTrophies( 2, Rarity::COMMON );
        }
        else if ( room.type == RoomType::FLAMES || room.type == RoomType::SIEGE ) {
            // Something for the wounds.
            const Pos place = isFree( center, hero ) ? center : hero.pos;
            addPickup( { PickupType::HEART, place, 3, 0, 0, 0, 0 } );
        }
        else if ( room.type == RoomType::BOSS ) {
            if ( depth >= floorCount ) {
                state = RunState::VICTORY;

                Event victory;
                victory.type = EventType::VICTORY;
                victory.to = hero.pos;
                addEvent( std::move( victory ) );
                return;
            }

            addTrophies( 3, Rarity::RARE );

            if ( floor.at( floor.stairs ).type != TileType::STAIRS ) {
                Pos place = floor.isInside( floor.stairs ) && room.contains( floor.stairs ) && !isOpaque( floor.stairs ) ? floor.stairs : center;
                if ( place == hero.pos ) {
                    place = place + Pos{ 0, -1 };
                }

                floor.stairs = place;
                floor.at( place ).type = TileType::STAIRS;
            }
        }

        for ( size_t i = 0; i < items.size() && hero.isAlive(); ++i ) {
            const ItemInfo & info = getItem( items[i].itemId );
            if ( info.onRoomCleared != nullptr ) {
                info.onRoomCleared( *this, items[i] );
            }
        }
    }

    void World::_finishTurn()
    {
        nextStep();

        for ( size_t i = 0; i < enemies.size() && state == RunState::PLAYING; ++i ) {
            _applyTile( enemies[i] );
        }

        for ( size_t i = 0; i < enemies.size() && state == RunState::PLAYING; ++i ) {
            _applyStatuses( enemies[i] );
        }

        if ( state == RunState::PLAYING ) {
            for ( const Status status : { Status::STUN, Status::FROZEN, Status::FEAR, Status::CHARM } ) {
                if ( hero.has( status ) ) {
                    --hero[status];
                }
            }

            _applyStatuses( hero );
        }

        _updateBombs();
        _updateTiles();
        _removeDead();

        if ( state != RunState::PLAYING ) {
            updateVision();
            return;
        }

        if ( _isStairsReached ) {
            // Somebody has pushed the hero down.
            _enterFloor( depth + 1 );
            return;
        }

        _updateRooms();
        // Effects of items after a cleared room.
        _removeDead();

        ++run.turns;

        if ( abilityCooldown > 0 ) {
            --abilityCooldown;
        }

        if ( comboTurns > 0 && --comboTurns == 0 ) {
            combo = 0;
        }

        if ( ( run.turns + _freeSteps ) % stats.torchTurns == 0 && torch > 0 ) {
            addTorch( -1 );
        }

        updateVision();
    }

    void World::goToFloor( const int32_t newDepth )
    {
        _fallDamage = 0;
        _enterFloor( std::clamp( newDepth, 1, floorCount ) );
    }

    void World::finishChanges()
    {
        _removeDead();
        updateVision();
    }

    void World::_enterFloor( const int32_t newDepth )
    {
        assert( newDepth >= 1 && newDepth <= floorCount );

        _isStairsReached = false;
        _jumpWarning = { -1, -1 };

        const bool isEvolving = newDepth > 1 && ( newDepth - 1 ) / 2 != ( depth - 1 ) / 2;

        depth = newDepth;
        std::vector<Actor> friends;
        for ( const Actor & actor : enemies ) {
            if ( actor.isAlly && actor.isAlive() && friends.size() < 6 ) {
                friends.push_back( actor );
            }
        }

        enemies.clear();
        _newEnemies.clear();
        bombs.clear();
        shots.clear();
        hero.statuses = {};

        // The generator offers artifacts which the hero does not have, so his state must be correct already.
        floor = {};
        updateStats();
        generateFloor( *this );

        assert( floor.cells.size() == static_cast<size_t>( floor.width ) * floor.height );

        hero.pos = floor.start;
        _heroPlaces.fill( getTileCenter( hero.pos ) );
        _registerEnemies( true );

        // Friends follow the hero.
        for ( Actor & actor : friends ) {
            for ( int32_t i = 0; i < 24; ++i ) {
                const Pos place = hero.pos + directions8[static_cast<size_t>( i ) % directions8.size()] * ( i / 8 + 1 );
                if ( isFree( place, actor ) && !isOpaque( place ) && floor.at( place ).type != TileType::CHASM && hasLineOfSight( hero.pos, place ) ) {
                    actor.pos = place;
                    actor.intent = {};
                    enemies.push_back( actor );
                    break;
                }
            }
        }

        for ( Room & room : floor.rooms ) {
            room.isEntered = room.contains( hero.pos );
            room.isCleared = room.wavesLeft == 0
                             && std::none_of( enemies.begin(), enemies.end(), [&room]( const Actor & enemy ) { return !enemy.isAlly && room.contains( enemy.pos ); } );
        }

        _step = 0;

        Event event;
        event.type = EventType::NEW_FLOOR;
        event.to = hero.pos;
        event.value = depth;
        addEvent( std::move( event ) );

        announceFloorEvent( *this );

        if ( isEvolving ) {
            addFloatingText( hero.pos, _( "You have evolved!" ) );
            heal( hero, hero.maxHp / 2 );
        }

        if ( depth > 1 ) {
            addTorch( 25 );

            // The fall never kills.
            const int32_t fallDamage = std::min( _fallDamage, hero.hp - 1 );
            if ( fallDamage > 0 ) {
                hero.hp -= fallDamage;
                run.damageTaken += fallDamage;

                Event hit;
                hit.type = EventType::HIT;
                hit.actorId = heroId;
                hit.monsterId = hero.monsterId;
                hit.from = hero.pos;
                hit.to = hero.pos;
                hit.value = fallDamage;
                addEvent( std::move( hit ) );
            }
        }

        _fallDamage = 0;

        for ( size_t i = 0; i < items.size() && hero.isAlive(); ++i ) {
            const ItemInfo & info = getItem( items[i].itemId );
            if ( info.onNewFloor != nullptr ) {
                info.onNewFloor( *this, items[i] );
            }
        }

        _removeDead();
        updateVision();
    }
}
