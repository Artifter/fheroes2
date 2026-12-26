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

#include "dungeon_items.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <utility>

#include "artifact.h"
#include "dungeon_enemies.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // The view highlights the item and shows that something happened because of it.
    void reportPower( World & world, const OwnedItem & item, const Pos & pos )
    {
        Event event;
        event.type = EventType::ITEM_POWER;
        event.itemId = item.itemId;
        event.to = pos;
        world.addEvent( std::move( event ) );
    }

    void reportProjectile( World & world, const Pos & from, const Pos & to, const Projectile type )
    {
        Event event;
        event.type = EventType::PROJECTILE;
        event.actorId = heroId;
        event.from = from;
        event.to = to;
        event.value = static_cast<int32_t>( type );
        world.addEvent( std::move( event ) );
    }

    // Damage caused by a power of an item. 'previousDepth' is the depth of the damage which caused this one.
    Damage makeDamage( const int32_t amount, const Element element, const int32_t previousDepth, const Pos & direction = { 0, 0 } )
    {
        Damage damage;
        damage.amount = amount;
        damage.element = element;
        damage.sourceId = heroId;
        damage.direction = direction;
        damage.depth = previousDepth + 1;
        return damage;
    }

    bool isChainTooLong( const Damage & damage )
    {
        return damage.depth >= maxChainDepth;
    }

    bool isEnemy( const Actor & actor )
    {
        return actor.id != heroId && actor.isAlive() && !actor.isAlly && !actor.has( Status::CHARM );
    }

    // Everything that happens to one enemy can kill or move others, so they are remembered by their IDs.
    std::vector<int32_t> getIds( const std::vector<Actor *> & actors )
    {
        std::vector<int32_t> ids;
        ids.reserve( actors.size() );

        for ( const Actor * actor : actors ) {
            if ( actor != nullptr && isEnemy( *actor ) ) {
                ids.push_back( actor->id );
            }
        }

        return ids;
    }

    Actor * getEnemyById( World & world, const int32_t id )
    {
        Actor * actor = world.getActorById( id );
        return ( actor != nullptr && isEnemy( *actor ) ) ? actor : nullptr;
    }

    Actor * getEnemyAt( World & world, const Pos & pos )
    {
        Actor * actor = world.getActorAt( pos );
        return ( actor != nullptr && isEnemy( *actor ) ) ? actor : nullptr;
    }

    void hurtAll( World & world, const std::vector<Actor *> & actors, const Damage & damage )
    {
        for ( const int32_t id : getIds( actors ) ) {
            if ( Actor * actor = getEnemyById( world, id ); actor != nullptr ) {
                world.hurt( *actor, damage );
            }
        }
    }

    void addStatusToAll( World & world, const std::vector<Actor *> & actors, const Status status, const int32_t turns )
    {
        for ( const int32_t id : getIds( actors ) ) {
            if ( Actor * actor = getEnemyById( world, id ); actor != nullptr ) {
                world.addStatus( *actor, status, turns );
            }
        }
    }

    // Launches a projectile which hurts the first enemy on its way. Returns true if somebody was hit.
    bool shoot( World & world, const Pos & from, const Pos & direction, const int32_t range, const Projectile type, Damage damage )
    {
        Actor * target = world.findTarget( from, direction, range, true );
        if ( target == nullptr || !isEnemy( *target ) ) {
            return false;
        }

        reportProjectile( world, from, target->pos, type );

        damage.direction = direction;
        world.hurt( *target, damage );
        return true;
    }

    // Counts something and returns true every 'period' times.
    bool countUp( OwnedItem & item, const int32_t period )
    {
        ++item.counter;
        if ( item.counter < period ) {
            return false;
        }

        item.counter = 0;
        return true;
    }

    void addPickup( World & world, const PickupType type, const Pos & pos, const int32_t value, const int32_t itemId = 0 )
    {
        Pickup pickup;
        pickup.type = type;
        pickup.pos = pos;
        pickup.value = value;
        pickup.itemId = itemId;
        world.addPickup( pickup );
    }

    // Returns a free tile next to the position where something can be put, or the position itself.
    Pos getPlaceForPickup( World & world, const Pos & center )
    {
        for ( const Pos & direction : directions8 ) {
            const Pos pos = center + direction;
            const TileType type = world.floor.at( pos ).type;

            if ( type != TileType::FLOOR || !world.isFree( pos, world.hero ) ) {
                continue;
            }

            if ( std::none_of( world.floor.pickups.begin(), world.floor.pickups.end(), [&pos]( const Pickup & pickup ) { return pickup.pos == pos; } ) ) {
                return pos;
            }
        }

        return center;
    }

    void revealFloor( World & world )
    {
        for ( Cell & cell : world.floor.cells ) {
            if ( cell.type != TileType::NOTHING ) {
                cell.isExplored = true;
            }
        }
    }

    void layGoldenEgg( World & world, const OwnedItem & item )
    {
        const Pos pos = getPlaceForPickup( world, world.hero.pos );
        addPickup( world, PickupType::ARTIFACT, pos, 0, getRandomItem( world ) );
        reportPower( world, item, pos );
    }

    std::vector<ItemInfo> createItems()
    {
        std::vector<ItemInfo> items;
        items.reserve( 60 );

        const auto add = [&items]( const int32_t artifactId, const Rarity rarity, const char * name, const char * description ) -> ItemInfo & {
            ItemInfo info;
            info.id = static_cast<int32_t>( items.size() ) + 1;
            info.artifactId = artifactId;
            info.name = name;
            info.description = description;
            info.rarity = rarity;

            items.push_back( info );
            return items.back();
        };

        // ------------------------------------------------ Common items

        {
            ItemInfo & info = add( Artifact::EVERHOT_LAVA_ROCK, Rarity::COMMON, gettext_noop( "Everhot Lava Rock" ),
                                   gettext_noop( "You leave a trail of fire behind you, and fire cannot hurt you." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.isFireproof = true; };
            info.onStep = []( World & world, OwnedItem & /* unused */, const Pos & from ) { world.addFire( from, 4 ); };
        }
        {
            ItemInfo & info = add( Artifact::SNAKE_RING, Rarity::COMMON, gettext_noop( "Snake-Ring" ), gettext_noop( "Everything you hurt is poisoned for 4 turns." ) );
            info.onHit = []( World & world, OwnedItem & /* unused */, Actor & target, const Damage & damage ) {
                if ( damage.element != Element::POISON && !isChainTooLong( damage ) && isEnemy( target ) ) {
                    world.addStatus( target, Status::POISON, 4 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::GIANT_FLAIL, Rarity::COMMON, gettext_noop( "Giant Flail" ),
                                   gettext_noop( "Your attacks throw enemies 3 tiles away. Walls and other enemies break their bones." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { attack.push += 3; };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_POUCH_GEMS, Rarity::COMMON, gettext_noop( "Endless Pouch of Gems" ),
                                   gettext_noop( "You also attack backwards and to both sides." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) {
                const Pos side{ attack.direction.y, attack.direction.x };
                attack.extraDirections.push_back( side );
                attack.extraDirections.push_back( side * -1 );
                attack.extraDirections.push_back( attack.direction * -1 );
            };
        }
        {
            ItemInfo & info = add( Artifact::TELESCOPE, Rarity::COMMON, gettext_noop( "Telescope" ),
                                   gettext_noop( "Your blows reach 1 tile farther, your shots fly 3 tiles farther." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) {
                ++stats.reach;
                if ( stats.shootingRange > 0 ) {
                    stats.shootingRange += 3;
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::STEALTH_SHIELD, Rarity::COMMON, gettext_noop( "Stealth Shield" ),
                                   gettext_noop( "You deal triple damage to enemies that sleep, flee or cannot move." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                const Actor * target = world.findTarget( world.hero.pos, attack.direction, std::max( attack.reach, attack.shootingRange ), true );
                if ( target != nullptr && isEnemy( *target )
                     && ( !target->isAwake || target->has( Status::STUN ) || target->has( Status::FROZEN ) || target->has( Status::FEAR ) ) ) {
                    attack.damage *= 3;
                    reportPower( world, item, target->pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::MEDAL_COURAGE, Rarity::COMMON, gettext_noop( "Medal of Courage" ),
                                   gettext_noop( "You deal 3 more damage while you have half of your health or less." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.hero.hp * 2 <= world.hero.maxHp ) {
                    attack.damage += 3;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::NOMAD_BOOTS_MOBILITY, Rarity::COMMON, gettext_noop( "Nomad Boots" ),
                                   gettext_noop( "Every step adds 1 damage to your next attack, up to 3." ) );
            info.onStep = []( World & /* unused */, OwnedItem & item, const Pos & /* unused */ ) { item.counter = std::min( item.counter + 1, 3 ); };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( item.counter > 0 ) {
                    attack.damage += item.counter;
                    item.counter = 0;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::TRAVELER_BOOTS_MOBILITY, Rarity::COMMON, gettext_noop( "Traveler's Boots" ),
                                   gettext_noop( "Every 3rd step is so quick that enemies do not move." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.freeStepPeriod = 3; };
        }
        {
            ItemInfo & info = add( Artifact::GOLDEN_HORSESHOE, Rarity::COMMON, gettext_noop( "Golden Horseshoe" ),
                                   gettext_noop( "20% more critical hits, and each of them knocks out 3 gold." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.criticalChance += 20; };
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( damage.isCritical ) {
                    reportPower( world, item, target.pos );
                    world.addGold( 3, target.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::GAMBLER_LUCKY_COIN, Rarity::COMMON, gettext_noop( "Gambler's Lucky Coin" ),
                                   gettext_noop( "Heads: your attack deals triple damage. Tails: it deals only 1." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.chance( 50 ) ) {
                    attack.damage *= 3;
                    reportPower( world, item, world.hero.pos );
                }
                else {
                    attack.damage = 1;
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::TRUE_COMPASS_MOBILITY, Rarity::COMMON, gettext_noop( "True Compass" ),
                                   gettext_noop( "You know the whole map and find a key at the start of every floor." ) );
            const auto useCompass = []( World & world, OwnedItem & item ) {
                revealFloor( world );
                addPickup( world, PickupType::KEY, getPlaceForPickup( world, world.hero.pos ), 1 );
                reportPower( world, item, world.hero.pos );
            };
            info.onPickup = useCompass;
            info.onNewFloor = useCompass;
        }
        {
            ItemInfo & info = add( Artifact::KINETIC_PENDANT, Rarity::COMMON, gettext_noop( "Kinetic Pendant" ),
                                   gettext_noop( "4 steps charge a wave: 2 damage to everyone within 2 tiles, and they fly away." ) );
            info.onStep = []( World & world, OwnedItem & item, const Pos & /* unused */ ) {
                // The wave waits for somebody to hit.
                if ( item.counter < 4 ) {
                    ++item.counter;
                }

                const std::vector<int32_t> ids = getIds( world.getEnemiesAround( world.hero.pos, 2 ) );
                if ( item.counter < 4 || ids.empty() ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );

                for ( const int32_t id : ids ) {
                    Actor * target = getEnemyById( world, id );
                    if ( target == nullptr ) {
                        continue;
                    }

                    const Pos direction = getDirection( world.hero.pos, target->pos );
                    world.hurt( *target, makeDamage( 2, Element::PHYSICAL, 0, direction ) );

                    target = getEnemyById( world, id );
                    if ( target != nullptr ) {
                        world.push( *target, direction, 2, 1 );
                    }
                }
            };
        }
        {
            ItemInfo & info
                = add( Artifact::SPIKED_SHIELD, Rarity::COMMON, gettext_noop( "Spiked Shield" ), gettext_noop( "Everyone who hurts you gets 3 damage back." ) );
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                if ( Actor * enemy = getEnemyById( world, damage.sourceId ); enemy != nullptr ) {
                    reportPower( world, item, enemy->pos );
                    world.hurt( *enemy, makeDamage( 3, Element::PHYSICAL, damage.depth, damage.direction * -1 ) );
                }
            };
        }
        {
            ItemInfo & info
                = add( Artifact::MAGE_RING, Rarity::COMMON, gettext_noop( "Mage's Ring" ), gettext_noop( "Every kill makes your ability ready 4 turns earlier." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & /* unused */, const Damage & /* unused */ ) {
                if ( world.abilityCooldown > 0 ) {
                    world.abilityCooldown = std::max( 0, world.abilityCooldown - 4 );
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::WIZARD_HAT, Rarity::COMMON, gettext_noop( "Wizard's Hat" ),
                                   gettext_noop( "Your ability also shoots magic bolts in 8 directions, 3 damage each." ) );
            info.onAbility = []( World & world, OwnedItem & item ) {
                reportPower( world, item, world.hero.pos );
                for ( const Pos & direction : directions8 ) {
                    shoot( world, world.hero.pos, direction, 6, Projectile::MAGIC, makeDamage( 3, Element::HOLY, 0 ) );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::WITCHES_BROACH, Rarity::COMMON, gettext_noop( "Witch's Broach" ),
                                   gettext_noop( "Killed enemies poison everyone within 2 tiles for 6 turns." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                const std::vector<Actor *> enemies = world.getEnemiesAround( target.pos, 2 );
                if ( !getIds( enemies ).empty() ) {
                    reportPower( world, item, target.pos );
                    addStatusToAll( world, enemies, Status::POISON, 6 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::HIDEOUS_MASK, Rarity::COMMON, gettext_noop( "Hideous Mask" ),
                                   gettext_noop( "When you are hurt, everyone within 3 tiles runs away for 3 turns." ) );
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 0 ) {
                    reportPower( world, item, world.hero.pos );
                    addStatusToAll( world, world.getEnemiesAround( world.hero.pos, 3 ), Status::FEAR, 3 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_CORD_WOOD, Rarity::COMMON, gettext_noop( "Endless Cord of Wood" ),
                                   gettext_noop( "Your torch burns twice as long, and every 3rd hit sets the enemy on fire." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.torchTurns *= 2; };
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( damage.element != Element::FIRE && !isChainTooLong( damage ) && isEnemy( target ) && countUp( item, 3 ) ) {
                    reportPower( world, item, target.pos );
                    world.addStatus( target, Status::BURNING, 4 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::FOUR_LEAF_CLOVER, Rarity::COMMON, gettext_noop( "Four-Leaf Clover" ),
                                   gettext_noop( "Killed enemies drop a heart in 1 of 10 cases, and you find better artifacts." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.luck += 30; };
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & /* unused */ ) {
                if ( world.chance( 10 ) ) {
                    addPickup( world, PickupType::HEART, target.pos, 2 );
                    reportPower( world, item, target.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::PENDANT_LIFE, Rarity::COMMON, gettext_noop( "Pendant of Life" ),
                                   gettext_noop( "+1 maximum health after every 2nd cleared room, up to 6." ) );
            info.updateStats = []( HeroStats & stats, const World & world ) {
                for ( const OwnedItem & item : world.items ) {
                    if ( getItem( item.itemId ).artifactId == Artifact::PENDANT_LIFE ) {
                        stats.maxHp += item.counter / 2;
                    }
                }
            };
            info.onRoomCleared = []( World & world, OwnedItem & item ) {
                if ( item.counter >= 12 ) {
                    return;
                }

                ++item.counter;
                if ( item.counter % 2 == 0 ) {
                    reportPower( world, item, world.hero.pos );
                    world.updateStats();
                }
            };
        }

        // ------------------------------------------------ Rare items

        {
            ItemInfo & info = add( Artifact::THUNDER_MACE, Rarity::RARE, gettext_noop( "Thunder Mace" ),
                                   gettext_noop( "Every 3rd hit is struck by lightning: 2 more damage, also to 2 enemies nearby." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( damage.element == Element::LIGHTNING || isChainTooLong( damage ) || !countUp( item, 3 ) ) {
                    return;
                }

                reportPower( world, item, target.pos );
                const Pos center = target.pos;
                world.hurt( target, makeDamage( 2, Element::LIGHTNING, damage.depth ) );
                world.chainLightning( center, 2, makeDamage( 2, Element::LIGHTNING, damage.depth ) );
            };
        }
        {
            ItemInfo & info = add( Artifact::GOLDEN_BOW, Rarity::RARE, gettext_noop( "Golden Bow" ),
                                   gettext_noop( "You shoot arrows up to 4 tiles far, and they fly through 1 enemy." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.shootingRange = stats.shootingRange > 0 ? stats.shootingRange + 2 : 4; };
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { ++attack.pierce; };
        }
        {
            ItemInfo & info = add( Artifact::POWER_AXE, Rarity::RARE, gettext_noop( "Power Axe" ), gettext_noop( "You hit everyone around you with every attack." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { attack.isWhirlwind = true; };
        }
        {
            ItemInfo & info
                = add( Artifact::DRAGON_SWORD, Rarity::RARE, gettext_noop( "Dragon Sword" ), gettext_noop( "Every 3rd attack breathes fire 5 tiles far for 3 damage." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & /* unused */ ) { ++item.counter; };
            info.onTurn = []( World & world, OwnedItem & item ) {
                if ( item.counter < 3 ) {
                    return;
                }

                item.counter = 0;

                const Pos start = world.hero.pos;
                const Pos direction = world.hero.facing;
                Pos end = start;
                for ( int32_t i = 1; i <= 5 && !world.isOpaque( start + direction * i ); ++i ) {
                    end = start + direction * i;
                }

                if ( end == start ) {
                    return;
                }

                reportPower( world, item, start );
                reportProjectile( world, start, end, Projectile::FIREBALL );

                for ( Pos pos = start + direction; true; pos = pos + direction ) {
                    if ( Actor * target = getEnemyAt( world, pos ); target != nullptr ) {
                        world.hurt( *target, makeDamage( 3, Element::FIRE, 0, direction ) );
                    }
                    // The hero should not stand in his own fire.
                    if ( pos != start + direction ) {
                        world.addFire( pos, 2 );
                    }
                    if ( pos == end ) {
                        break;
                    }
                }
            };
        }
        {
            ItemInfo & info
                = add( Artifact::CASTER_BRACELET, Rarity::RARE, gettext_noop( "Caster's Bracelet" ), gettext_noop( "Your attacks jump to 2 more enemies nearby." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { attack.bounces += 2; };
        }
        {
            ItemInfo & info = add( Artifact::LIGHTNING_ROD, Rarity::RARE, gettext_noop( "Lightning Rod" ),
                                   gettext_noop( "Every kill sends lightning into 2 other enemies, 2 damage each." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) && world.getNearestEnemy( target.pos, 5, target.id ) != nullptr ) {
                    reportPower( world, item, target.pos );
                    world.chainLightning( target.pos, 2, makeDamage( 2, Element::LIGHTNING, damage.depth ) );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::EVERCOLD_ICICLE, Rarity::RARE, gettext_noop( "Evercold Icicle" ),
                                   gettext_noop( "Every 4th hit freezes the enemy. Frozen enemies take double damage." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) && isEnemy( target ) && countUp( item, 4 ) ) {
                    reportPower( world, item, target.pos );
                    world.addStatus( target, Status::FROZEN, 3 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::SEEING_EYE_PENDANT, Rarity::RARE, gettext_noop( "Seeing-eye Pendant" ),
                                   gettext_noop( "A magic eye flies with you and shoots the nearest enemy every 2nd turn." ) );
            info.onTurn = []( World & world, OwnedItem & item ) {
                item.counter = std::min( item.counter + 1, 2 );
                if ( item.counter < 2 ) {
                    return;
                }

                Actor * target = nullptr;
                for ( Actor * enemy : world.getVisibleEnemies() ) {
                    if ( isEnemy( *enemy ) && enemy->isAwake && world.hasLineOfSight( world.hero.pos, enemy->pos )
                         && ( target == nullptr || getDistance( world.hero.pos, enemy->pos ) < getDistance( world.hero.pos, target->pos ) ) ) {
                        target = enemy;
                    }
                }

                if ( target == nullptr ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );
                reportProjectile( world, world.hero.pos, target->pos, Projectile::MAGIC );
                world.hurt( *target, makeDamage( 1, Element::HOLY, 0, getDirection( world.hero.pos, target->pos ) ) );
            };
        }
        {
            ItemInfo & info = add( Artifact::SAILORS_ASTROLABE_MOBILITY, Rarity::RARE, gettext_noop( "Sailor's Astrolabe" ),
                                   gettext_noop( "2 stars circle around you and deal 2 damage to everyone they touch." ) );
            info.onTurn = []( World & world, OwnedItem & item ) {
                const size_t previousPlace = static_cast<size_t>( item.counter ) % directions8.size();
                const size_t place = ( previousPlace + 1 ) % directions8.size();
                item.counter = static_cast<int32_t>( place );

                for ( const size_t shift : { size_t{ 0 }, directions8.size() / 2 } ) {
                    const Pos from = world.hero.pos + directions8[( previousPlace + shift ) % directions8.size()];
                    const Pos to = world.hero.pos + directions8[( place + shift ) % directions8.size()];

                    reportProjectile( world, from, to, Projectile::MAGIC );

                    if ( Actor * target = getEnemyAt( world, to ); target != nullptr ) {
                        reportPower( world, item, to );
                        world.hurt( *target, makeDamage( 2, Element::HOLY, 0, getDirection( world.hero.pos, to ) ) );
                    }
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::PENDANT_DEATH, Rarity::RARE, gettext_noop( "Pendant of Death" ),
                                   gettext_noop( "Every 4th killed enemy rises again and fights for you." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & /* unused */ ) {
                if ( target.isBoss || target.isAlly || target.kind < 0 || !countUp( item, 4 ) ) {
                    return;
                }

                const auto allies = std::count_if( world.enemies.begin(), world.enemies.end(), []( const Actor & actor ) { return actor.isAlly && actor.isAlive(); } );
                if ( allies < 5 ) {
                    reportPower( world, item, target.pos );
                    world.spawnEnemy( target.kind, target.pos, true );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::SKULLCAP, Rarity::RARE, gettext_noop( "Skullcap" ),
                                   gettext_noop( "Killed enemies burst into bones that fly in 8 directions, 2 damage each." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                const Pos center = target.pos;
                bool isAnyoneHit = false;
                for ( const Pos & direction : directions8 ) {
                    isAnyoneHit = shoot( world, center, direction, 5, Projectile::BONE, makeDamage( 2, Element::PHYSICAL, damage.depth ) ) || isAnyoneHit;
                }

                if ( isAnyoneHit ) {
                    reportPower( world, item, center );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::FIZBIN_MISFORTUNE, Rarity::RARE, gettext_noop( "Fizbin of Misfortune" ),
                                   gettext_noop( "Cursed: you deal triple damage, but every hit hurts you 1 more." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { attack.damage *= 3; };
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 0 ) {
                    ++damage.amount;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::BLACK_PEARL, Rarity::RARE, gettext_noop( "Black Pearl" ), gettext_noop( "Cursed: +3 damage, but 3 less maximum health." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) {
                stats.damage += 3;
                stats.maxHp = std::max( 1, stats.maxHp - 3 );
            };
        }
        {
            ItemInfo & info = add( Artifact::WHITE_PEARL, Rarity::RARE, gettext_noop( "White Pearl" ),
                                   gettext_noop( "At full health you deal 1 more damage and hit 3 more tiles behind the enemy." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.hero.hp >= world.hero.maxHp ) {
                    ++attack.damage;
                    attack.reach += 3;
                    attack.pierce += 3;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_SACK_GOLD, Rarity::RARE, gettext_noop( "Endless Sack of Gold" ),
                                   gettext_noop( "Money is power: +1 damage for every 40 gold you carry." ) );
            info.onPickup = []( World & world, OwnedItem & /* unused */ ) { world.addGold( 20, world.hero.pos ); };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.gold >= 40 ) {
                    attack.damage += world.gold / 40;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::TAX_LIEN, Rarity::RARE, gettext_noop( "Tax Lien" ),
                                   gettext_noop( "You pay 10 gold for every point of damage instead of losing health." ) );
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                const int32_t paid = std::min( damage.amount, world.gold / 10 );
                if ( paid > 0 ) {
                    world.gold -= paid * 10;
                    damage.amount -= paid;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_POUCH_SULFUR, Rarity::RARE, gettext_noop( "Endless Pouch of Sulfur" ),
                                   gettext_noop( "Killed enemies explode: 2 damage to everyone next to them, except you." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) ) {
                    reportPower( world, item, target.pos );
                    world.explode( target.pos, 1, makeDamage( 2, Element::FIRE, damage.depth ), false );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::POWER_RING, Rarity::RARE, gettext_noop( "Power Ring" ), gettext_noop( "+1 damage." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { ++stats.damage; };
        }
        {
            ItemInfo & info
                = add( Artifact::GOLD_WATCH, Rarity::RARE, gettext_noop( "Gold Watch" ), gettext_noop( "After every kill all enemies you see lose 1 turn." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & /* unused */, const Damage & /* unused */ ) {
                // Once per turn is enough. The item is ready again when the counter is 0.
                if ( item.counter == 0 ) {
                    item.counter = 1;
                    reportPower( world, item, world.hero.pos );
                    addStatusToAll( world, world.getVisibleEnemies(), Status::STUN, 1 );
                }
            };
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter = 0; };
        }
        {
            ItemInfo & info
                = add( Artifact::FIRE_CLOAK, Rarity::RARE, gettext_noop( "Fire Cloak" ), gettext_noop( "Everyone next to you catches fire. Fire cannot hurt you." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.isFireproof = true; };
            info.onTurn = []( World & world, OwnedItem & item ) {
                for ( const int32_t id : getIds( world.getEnemiesAround( world.hero.pos, 1 ) ) ) {
                    Actor * enemy = getEnemyById( world, id );
                    if ( enemy != nullptr && !enemy->has( Status::BURNING ) ) {
                        reportPower( world, item, enemy->pos );
                        world.addStatus( *enemy, Status::BURNING, 3 );
                    }
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::HOLY_PENDANT, Rarity::RARE, gettext_noop( "Holy Pendant" ),
                                   gettext_noop( "Every 6th hit calls holy light: 2 damage to all enemies you see." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & /* unused */, const Damage & damage ) {
                if ( damage.element == Element::HOLY || isChainTooLong( damage ) || !countUp( item, 6 ) ) {
                    return;
                }

                reportPower( world, item, world.hero.pos );
                hurtAll( world, world.getVisibleEnemies(), makeDamage( 2, Element::HOLY, damage.depth ) );
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_POUCH_CRYSTAL, Rarity::RARE, gettext_noop( "Endless Pouch of Crystal" ),
                                   gettext_noop( "Killed enemies freeze everyone next to them for 2 turns." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                const std::vector<Actor *> enemies = world.getEnemiesAround( target.pos, 1 );
                if ( !getIds( enemies ).empty() ) {
                    reportPower( world, item, target.pos );
                    addStatusToAll( world, enemies, Status::FROZEN, 2 );
                }
            };
        }

        // ------------------------------------------------ Legendary items

        {
            ItemInfo & info = add( Artifact::ULTIMATE_SWORD, Rarity::LEGENDARY, gettext_noop( "Ultimate Sword" ),
                                   gettext_noop( "+2 damage, and your attacks go through 2 more tiles." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.damage += 2; };
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) {
                attack.reach += 2;
                attack.pierce += 2;
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_CLOAK, Rarity::LEGENDARY, gettext_noop( "Ultimate Cloak" ),
                                   gettext_noop( "It stops a hit completely and is ready again after 10 turns." ) );
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter = std::max( 0, item.counter - 1 ); };
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 0 && item.counter == 0 ) {
                    damage.amount = 0;
                    item.counter = 10;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_WAND, Rarity::LEGENDARY, gettext_noop( "Ultimate Wand" ), gettext_noop( "Your ability is ready 3 times faster." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.abilityCooldown = std::max( 2, ( stats.abilityCooldown + 2 ) / 3 ); };
            info.onPickup = []( World & world, OwnedItem & /* unused */ ) { world.abilityCooldown = 0; };
        }
        {
            ItemInfo & info
                = add( Artifact::ULTIMATE_SHIELD, Rarity::LEGENDARY, gettext_noop( "Ultimate Shield" ), gettext_noop( "You never lose more than 1 health at once." ) );
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 1 ) {
                    damage.amount = 1;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_STAFF, Rarity::LEGENDARY, gettext_noop( "Ultimate Staff" ),
                                   gettext_noop( "You attack in 3 directions at once: forward and both diagonals." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { ++stats.damage; };
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) {
                const Pos side{ attack.direction.y, attack.direction.x };
                attack.extraDirections.push_back( attack.direction + side );
                attack.extraDirections.push_back( attack.direction - side );
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_CROWN, Rarity::LEGENDARY, gettext_noop( "Ultimate Crown" ),
                                   gettext_noop( "Every 4th hit makes the enemy fight for you for 10 turns." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) && isEnemy( target ) && !target.isBoss && countUp( item, 4 ) ) {
                    reportPower( world, item, target.pos );
                    world.addStatus( target, Status::CHARM, 10 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::GOLDEN_GOOSE, Rarity::LEGENDARY, gettext_noop( "Golden Goose" ),
                                   gettext_noop( "It lays an artifact for you now and at the start of every floor." ) );
            info.onPickup = []( World & world, OwnedItem & item ) { layGoldenEgg( world, item ); };
            info.onNewFloor = []( World & world, OwnedItem & item ) { layGoldenEgg( world, item ); };
        }
        {
            ItemInfo & info
                = add( Artifact::BALLISTA, Rarity::LEGENDARY, gettext_noop( "Ballista of Quickness" ), gettext_noop( "Each of your attacks happens twice." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { ++attack.repeats; };
        }
        {
            ItemInfo & info = add( Artifact::BOOK_ELEMENTS, Rarity::LEGENDARY, gettext_noop( "Book of Elements" ),
                                   gettext_noop( "Every attack burns, freezes, poisons or jumps to 3 more enemies." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                switch ( world.random( 0, 3 ) ) {
                case 0:
                    attack.element = Element::FIRE;
                    attack.statuses.emplace_back( Status::BURNING, 4 );
                    break;
                case 1:
                    attack.element = Element::ICE;
                    attack.statuses.emplace_back( Status::FROZEN, 2 );
                    break;
                case 2:
                    attack.element = Element::POISON;
                    attack.statuses.emplace_back( Status::POISON, 8 );
                    break;
                default:
                    attack.element = Element::LIGHTNING;
                    attack.bounces += 3;
                    break;
                }

                ++attack.damage;
                reportPower( world, item, world.hero.pos );
            };
        }
        {
            ItemInfo & info
                = add( Artifact::ANKH, Rarity::LEGENDARY, gettext_noop( "Ankh" ), gettext_noop( "When you die, you return to life with full health. It works once." ) );
            info.onDeath = []( World & world, OwnedItem & item ) {
                if ( item.counter != 0 ) {
                    return false;
                }

                item.counter = 1;
                world.hero.hp = world.hero.maxHp;
                reportPower( world, item, world.hero.pos );
                addStatusToAll( world, world.getVisibleEnemies(), Status::STUN, 2 );
                return true;
            };
        }
        {
            ItemInfo & info = add( Artifact::ENCHANTED_HOURGLASS, Rarity::LEGENDARY, gettext_noop( "Enchanted Hourglass" ),
                                   gettext_noop( "Every 4th turn time stops for all enemies you see." ) );
            info.onTurn = []( World & world, OwnedItem & item ) {
                const std::vector<Actor *> enemies = world.getVisibleEnemies();
                item.counter = std::min( item.counter + 1, 4 );
                if ( item.counter < 4 || getIds( enemies ).empty() ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );
                addStatusToAll( world, enemies, Status::STUN, 1 );
            };
        }
        {
            ItemInfo & info = add( Artifact::FOREMOST_SCROLL, Rarity::LEGENDARY, gettext_noop( "Foremost Scroll" ),
                                   gettext_noop( "Everything you hit explodes and hurts everyone around, except you." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & /* unused */, Attack & attack ) { ++attack.explosionRadius; };
        }

        return items;
    }

    bool isAvailable( const World & world, const ItemInfo & info )
    {
        if ( world.hasItem( info.id ) ) {
            return false;
        }

        return std::none_of( world.floor.pickups.begin(), world.floor.pickups.end(),
                             [&info]( const Pickup & pickup ) { return pickup.type == PickupType::ARTIFACT && pickup.itemId == info.id; } );
    }
}

namespace Dungeon
{
    const std::vector<ItemInfo> & getItems()
    {
        static const std::vector<ItemInfo> items = createItems();
        return items;
    }

    const ItemInfo & getItem( const int32_t itemId )
    {
        const std::vector<ItemInfo> & items = getItems();
        assert( itemId > 0 && static_cast<size_t>( itemId ) <= items.size() );

        return items[static_cast<size_t>( std::clamp( itemId, 1, static_cast<int32_t>( items.size() ) ) - 1 )];
    }

    int32_t getRandomItem( World & world, const Rarity minRarity /* = Rarity::COMMON */ )
    {
        std::array<std::vector<int32_t>, 3> candidates;
        for ( const ItemInfo & info : getItems() ) {
            if ( isAvailable( world, info ) ) {
                candidates[static_cast<size_t>( info.rarity )].push_back( info.id );
            }
        }

        const int32_t luck = std::max( 0, world.stats.luck );
        std::array<int32_t, 3> weights{ 55, 33 + luck / 2, 12 + luck / 4 };

        for ( size_t i = 0; i < weights.size(); ++i ) {
            if ( candidates[i].empty() || i < static_cast<size_t>( minRarity ) ) {
                weights[i] = 0;
            }
        }

        const int32_t total = weights[0] + weights[1] + weights[2];
        if ( total == 0 ) {
            // There is nothing suitable left. Anything else that the hero does not have is better than a duplicate.
            for ( const std::vector<int32_t> & ids : candidates ) {
                if ( !ids.empty() ) {
                    return ids[static_cast<size_t>( world.random( 0, static_cast<int32_t>( ids.size() ) - 1 ) )];
                }
            }

            return world.random( 1, static_cast<int32_t>( getItems().size() ) );
        }

        int32_t roll = world.random( 1, total );
        size_t rarity = 0;
        while ( roll > weights[rarity] ) {
            roll -= weights[rarity];
            ++rarity;
        }

        const std::vector<int32_t> & ids = candidates[rarity];
        return ids[static_cast<size_t>( world.random( 0, static_cast<int32_t>( ids.size() ) - 1 ) )];
    }

    int32_t getItemPrice( const int32_t itemId )
    {
        // The same item always has the same price.
        const int32_t difference = ( itemId * 7 ) % 5 - 2;

        switch ( getItem( itemId ).rarity ) {
        case Rarity::COMMON:
            return 25 + difference;
        case Rarity::RARE:
            return 45 + difference * 2;
        case Rarity::LEGENDARY:
            return 80 + difference * 3;
        default:
            assert( 0 );
            break;
        }

        return 25;
    }
}
