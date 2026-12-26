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
#include "monster.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // The view highlights the item and shows its animation at this place. The direction is needed for attacks. 'isBad' means that the hero was unlucky.
    void reportPower( World & world, const OwnedItem & item, const Pos & pos, const Pos & direction = {}, const bool isBad = false )
    {
        Event event;
        event.type = EventType::ITEM_POWER;
        event.itemId = item.itemId;
        event.from = { pos.x - direction.x, pos.y - direction.y };
        event.to = pos;
        event.flag = isBad;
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

    // More friends would make the turns long and the corridors blocked.
    constexpr int32_t maxAllies{ 5 };

    int32_t countAllies( const World & world )
    {
        return static_cast<int32_t>( std::count_if( world.enemies.begin(), world.enemies.end(), []( const Actor & actor ) { return actor.isAlly && actor.isAlive(); } ) );
    }

    // Makes new friends strong enough to survive. Elite creatures have already been trained.
    void trainAllies( World & world, OwnedItem & /* unused */ )
    {
        for ( Actor & actor : world.enemies ) {
            if ( actor.isAlly && actor.isAlive() && !actor.isElite && actor.kind >= 0 ) {
                actor.isElite = true;
                actor.damage += 2;
                actor.maxHp += 6;
                actor.hp = actor.maxHp;
            }
        }
    }

    // Protects from burning only, not from the breath of a dragon: otherwise the last floors would be too easy.
    void stopBurning( World & world, OwnedItem & /* unused */, Damage & damage )
    {
        // Explosions of the hero's own bombs do not have a source as well, but their depth is smaller.
        if ( damage.element == Element::FIRE && damage.sourceId == 0 && damage.depth >= 2 ) {
            damage.amount = 0;
            world.hero[Status::BURNING] = 0;
        }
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

    bool hasArtifact( const World & world, const int32_t artifactId )
    {
        return std::any_of( world.items.begin(), world.items.end(), [artifactId]( const OwnedItem & item ) { return getItem( item.itemId ).artifactId == artifactId; } );
    }

    // Several items need to remember one more place.
    int32_t packPos( const Pos & pos )
    {
        return pos.y * 1024 + pos.x;
    }

    Pos unpackPos( const int32_t value )
    {
        return { value % 1024, value / 1024 };
    }

    void giveBombs( World & world, const OwnedItem & item, const int32_t count )
    {
        constexpr int32_t maxBombs{ 9 };

        int32_t & bombs = world.consumables[static_cast<size_t>( Consumable::SULFUR )];
        if ( bombs < maxBombs ) {
            bombs = std::min( bombs + count, maxBombs );
            reportPower( world, item, world.hero.pos );
        }
    }

    // Returns false if somebody cannot stand at the new place.
    bool swapPlaces( World & world, Actor & actor )
    {
        Actor & hero = world.hero;
        const TileType type = world.floor.at( actor.pos ).type;
        if ( actor.isBoss || actor.isHeavy || type == TileType::CHASM || type == TileType::STAIRS || !world.isPassable( actor.pos, hero )
             || !world.isPassable( hero.pos, actor ) ) {
            return false;
        }

        std::swap( hero.pos, actor.pos );

        for ( const Actor * moved : { &hero, &actor } ) {
            Event event;
            event.type = EventType::MOVE;
            event.actorId = moved->id;
            event.from = moved == &hero ? actor.pos : hero.pos;
            event.to = moved->pos;
            event.value = 3;
            world.addEvent( std::move( event ) );
        }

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

    ItemInfo & findArtifact( std::vector<ItemInfo> & items, const int32_t artifactId )
    {
        const auto iter = std::find_if( items.begin(), items.end(), [artifactId]( const ItemInfo & info ) { return info.artifactId == artifactId; } );
        assert( iter != items.end() );
        return *iter;
    }

    std::vector<ItemInfo> createItems()
    {
        std::vector<ItemInfo> items;
        // References to items must stay valid.
        items.reserve( 100 );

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
            ItemInfo & info = add( Artifact::SNAKE_RING, Rarity::COMMON, gettext_noop( "Snake-Ring" ), gettext_noop( "Everything you hurt is poisoned for 4 turns." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( damage.element != Element::POISON && !isChainTooLong( damage ) && isEnemy( target ) ) {
                    reportPower( world, item, target.pos );
                    world.addStatus( target, Status::POISON, 4 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::GIANT_FLAIL, Rarity::COMMON, gettext_noop( "Giant Flail" ),
                                   gettext_noop( "Your attacks throw enemies 3 tiles away. Hitting a wall hurts and stuns them." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                attack.push += 3;
                reportPower( world, item, world.hero.pos + attack.direction, attack.direction );
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_POUCH_GEMS, Rarity::COMMON, gettext_noop( "Endless Pouch of Gems" ),
                                   gettext_noop( "Every attack also throws gems in all other directions, 2 damage each." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                bool isAnyoneHit = false;
                for ( const Pos & direction : directions8 ) {
                    if ( direction != attack.direction ) {
                        isAnyoneHit = shoot( world, world.hero.pos, direction, 5, Projectile::ICE, makeDamage( 2, Element::PHYSICAL, attack.depth ) ) || isAnyoneHit;
                    }
                }

                if ( isAnyoneHit ) {
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::TELESCOPE, Rarity::COMMON, gettext_noop( "Telescope" ),
                                   gettext_noop( "You attack 1 tile farther, and enemies that are not next to you take 2 more damage." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) {
                ++stats.reach;
                if ( stats.shootingRange > 0 ) {
                    ++stats.shootingRange;
                }
            };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                const Actor * target = world.findTarget( world.hero.pos, attack.direction, std::max( attack.reach, attack.shootingRange ), true );
                if ( target != nullptr && getRange( world.hero.pos, target->pos ) > 1 ) {
                    attack.damage += 2;
                    reportPower( world, item, target->pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::STEALTH_SHIELD, Rarity::COMMON, gettext_noop( "Stealth Shield" ),
                                   gettext_noop( "+2 damage to enemies that are not hurt yet, sleep or cannot move." ) );

            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                const Actor * target = world.findTarget( world.hero.pos, attack.direction, std::max( attack.reach, attack.shootingRange ), true );
                if ( target != nullptr && isEnemy( *target )
                     && ( target->hp >= target->maxHp || !target->isAwake || target->has( Status::STUN ) || target->has( Status::FROZEN ) ) ) {
                    attack.damage += 2;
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
                    reportPower( world, item, world.hero.pos, attack.direction );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::GOLDEN_HORSESHOE, Rarity::COMMON, gettext_noop( "Golden Horseshoe" ),
                                   gettext_noop( "+20% chance to deal double damage, and every such hit drops 3 gold." ) );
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
            info.onAttackReady = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.chance( 50 ) ) {
                    attack.damage *= 3;
                    reportPower( world, item, world.hero.pos );
                }
                else {
                    attack.damage = 1;
                    reportPower( world, item, world.hero.pos, {}, true );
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
                                   gettext_noop( "5 steps charge a wave: 2 damage to everyone within 2 tiles, and they fly away." ) );
            info.onStep = []( World & world, OwnedItem & item, const Pos & /* unused */ ) {
                // The wave waits for somebody to hit.
                if ( item.counter < 5 ) {
                    ++item.counter;
                }

                const std::vector<int32_t> ids = getIds( world.getEnemiesAround( world.hero.pos, 2 ) );
                if ( item.counter < 5 || ids.empty() ) {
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
            ItemInfo & info = add( Artifact::MAGE_RING, Rarity::COMMON, gettext_noop( "Mage's Ring" ),
                                   gettext_noop( "Kills make your ability ready at once, and it gives your next attack +3 damage." ) );

            // The counter: 1 is the bonus for the next attack, 2 means that somebody was killed in this turn.
            info.onKill = []( World & world, OwnedItem & item, const Actor & /* unused */, const Damage & /* unused */ ) {
                item.counter |= 2;
                if ( world.abilityCooldown > 0 ) {
                    world.abilityCooldown = 0;
                    reportPower( world, item, world.hero.pos );
                }
            };
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter &= 1; };
            info.onAbility = []( World & world, OwnedItem & item ) {
                // The ability itself has killed somebody.
                if ( ( item.counter & 2 ) != 0 ) {
                    world.abilityCooldown = 0;
                    reportPower( world, item, world.hero.pos );
                }
                item.counter = 1;
            };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( ( item.counter & 1 ) != 0 ) {
                    item.counter = 0;
                    attack.damage += 3;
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
                                   gettext_noop( "Killed enemies poison everyone within 3 tiles for 8 turns." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                const std::vector<Actor *> enemies = world.getEnemiesAround( target.pos, 3 );
                if ( !getIds( enemies ).empty() ) {
                    reportPower( world, item, target.pos );
                    addStatusToAll( world, enemies, Status::POISON, 8 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::HIDEOUS_MASK, Rarity::COMMON, gettext_noop( "Hideous Mask" ),
                                   gettext_noop( "When you are hurt, everyone near runs away and takes 1 more damage for 4 turns." ) );
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 0 ) {
                    reportPower( world, item, world.hero.pos );
                    const std::vector<Actor *> enemies = world.getEnemiesAround( world.hero.pos, 3 );
                    addStatusToAll( world, enemies, Status::FEAR, 4 );
                    addStatusToAll( world, enemies, Status::MARK, 4 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_CORD_WOOD, Rarity::COMMON, gettext_noop( "Endless Cord of Wood" ),
                                   gettext_noop( "Your torch burns twice as long, and every 3rd hit burns the enemy for 4 turns." ) );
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
                                   gettext_noop( "1 of 6 killed enemies drops a heart, and you find better artifacts." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.luck += 30; };
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & /* unused */ ) {
                if ( world.chance( 17 ) ) {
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
        {
            ItemInfo & info = add( Artifact::POWER_RING, Rarity::COMMON, gettext_noop( "Power Ring" ),
                                   gettext_noop( "Every 2nd kill adds 1 damage, up to 4. You lose it all when you are hurt." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & /* unused */ ) {
                if ( item.counter < 8 && ++item.counter % 2 == 0 ) {
                    reportPower( world, item, target.pos );
                }
            };
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & attack ) { attack.damage += item.counter / 2; };
            info.onHurt = []( World & /* unused */, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 0 ) {
                    item.counter = 0;
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_POUCH_CRYSTAL, Rarity::COMMON, gettext_noop( "Endless Pouch of Crystal" ),
                                   gettext_noop( "Killed enemies freeze everyone within 3 tiles for 3 turns." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                const std::vector<Actor *> enemies = world.getEnemiesAround( target.pos, 3 );
                if ( !getIds( enemies ).empty() ) {
                    reportPower( world, item, target.pos );
                    addStatusToAll( world, enemies, Status::FROZEN, 3 );
                }
            };
        }

        // ------------------------------------------------ Rare items

        {
            ItemInfo & info = add( Artifact::EVERHOT_LAVA_ROCK, Rarity::RARE, gettext_noop( "Everhot Lava Rock" ),
                                   gettext_noop( "You leave a trail of fire behind you, and you cannot burn." ) );
            info.onHurt = stopBurning;
            info.onTurn = []( World & world, OwnedItem & /* unused */ ) { world.hero[Status::BURNING] = 0; };
            info.onStep = []( World & world, OwnedItem & /* unused */, const Pos & from ) { world.addFire( from, 2 ); };
        }
        {
            ItemInfo & info = add( Artifact::TRAVELER_BOOTS_MOBILITY, Rarity::RARE, gettext_noop( "Traveler's Boots" ),
                                   gettext_noop( "You run twice as fast: enemies do not move after every 2nd step." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.freeStepPeriod = 2; };
        }
        {
            ItemInfo & info = add( Artifact::THUNDER_MACE, Rarity::RARE, gettext_noop( "Thunder Mace" ),
                                   gettext_noop( "Every 3rd hit is struck by lightning: 3 more damage, also to 2 enemies nearby." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( damage.element == Element::LIGHTNING || isChainTooLong( damage ) || !countUp( item, 3 ) ) {
                    return;
                }

                reportPower( world, item, target.pos );
                const Pos center = target.pos;
                world.hurt( target, makeDamage( 3, Element::LIGHTNING, damage.depth ) );
                world.chainLightning( center, 2, makeDamage( 3, Element::LIGHTNING, damage.depth ) );
            };
        }
        {
            ItemInfo & info = add( Artifact::GOLDEN_BOW, Rarity::RARE, gettext_noop( "Golden Bow" ),
                                   gettext_noop( "You shoot arrows 5 tiles far, and they fly through 2 enemies." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.shootingRange = stats.shootingRange > 0 ? stats.shootingRange + 2 : 5; };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                attack.pierce += 2;
                reportPower( world, item, world.hero.pos, attack.direction );
            };
        }
        {
            ItemInfo & info
                = add( Artifact::POWER_AXE, Rarity::RARE, gettext_noop( "Power Axe" ), gettext_noop( "+1 damage, and every attack hits everyone around you." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                ++attack.damage;
                attack.isWhirlwind = true;
                reportPower( world, item, world.hero.pos, attack.direction );
            };
        }
        {
            ItemInfo & info
                = add( Artifact::DRAGON_SWORD, Rarity::RARE, gettext_noop( "Dragon Sword" ), gettext_noop( "Every 2nd attack breathes fire 5 tiles far for 4 damage." ) );
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & /* unused */ ) { ++item.counter; };
            info.onTurn = []( World & world, OwnedItem & item ) {
                if ( item.counter < 2 ) {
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

                reportPower( world, item, start, direction );
                reportProjectile( world, start, end, Projectile::FIREBALL );

                for ( Pos pos = start + direction; true; pos = pos + direction ) {
                    if ( Actor * target = getEnemyAt( world, pos ); target != nullptr ) {
                        world.hurt( *target, makeDamage( 4, Element::FIRE, 0, direction ) );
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
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                attack.bounces += 2;
                reportPower( world, item, world.hero.pos, attack.direction );
            };
        }
        {
            ItemInfo & info = add( Artifact::LIGHTNING_ROD, Rarity::RARE, gettext_noop( "Lightning Rod" ),
                                   gettext_noop( "Every kill sends lightning into 3 other enemies, 3 damage each." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) && world.getNearestEnemy( target.pos, 5, target.id ) != nullptr ) {
                    reportPower( world, item, target.pos );
                    world.chainLightning( target.pos, 3, makeDamage( 3, Element::LIGHTNING, damage.depth ) );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::EVERCOLD_ICICLE, Rarity::RARE, gettext_noop( "Evercold Icicle" ),
                                   gettext_noop( "Every 3rd hit freezes the enemy. Frozen enemies take double damage." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) && isEnemy( target ) && countUp( item, 3 ) ) {
                    reportPower( world, item, target.pos );
                    world.addStatus( target, Status::FROZEN, 3 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::SEEING_EYE_PENDANT, Rarity::RARE, gettext_noop( "Seeing-eye Pendant" ),
                                   gettext_noop( "A magic eye shoots the nearest enemy every 2nd turn for 1 damage." ) );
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
                const size_t place = static_cast<size_t>( item.counter + 1 ) % directions8.size();
                item.counter = static_cast<int32_t>( place );

                for ( const size_t shift : { size_t{ 0 }, directions8.size() / 2 } ) {
                    const Pos to = world.hero.pos + directions8[( place + shift ) % directions8.size()];

                    if ( Actor * target = getEnemyAt( world, to ); target != nullptr ) {
                        reportPower( world, item, to );
                        world.hurt( *target, makeDamage( 2, Element::HOLY, 0, getDirection( world.hero.pos, to ) ) );
                    }
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::PENDANT_DEATH, Rarity::RARE, gettext_noop( "Pendant of Death" ),
                                   gettext_noop( "Every 2nd killed enemy rises again, stronger, and fights for you." ) );
            info.onTurn = trainAllies;
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & /* unused */ ) {
                if ( target.isBoss || target.isAlly || target.kind < 0 || !countUp( item, 2 ) ) {
                    return;
                }

                if ( countAllies( world ) < maxAllies ) {
                    reportPower( world, item, target.pos );
                    world.spawnEnemy( target.kind, target.pos, true );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::SKULLCAP, Rarity::RARE, gettext_noop( "Skullcap" ),
                                   gettext_noop( "Killed enemies burst into bones that fly in 8 directions, 3 damage each." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) ) {
                    return;
                }

                const Pos center = target.pos;
                bool isAnyoneHit = false;
                for ( const Pos & direction : directions8 ) {
                    isAnyoneHit = shoot( world, center, direction, 5, Projectile::BONE, makeDamage( 3, Element::PHYSICAL, damage.depth ) ) || isAnyoneHit;
                }

                if ( isAnyoneHit ) {
                    reportPower( world, item, center );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::FIZBIN_MISFORTUNE, Rarity::RARE, gettext_noop( "Fizbin of Misfortune" ),
                                   gettext_noop( "Cursed: you deal triple damage, but every 2nd hit hurts you 1 more." ) );

            info.onAttackReady = []( World & world, OwnedItem & item, Attack & attack ) {
                attack.damage *= 3;
                reportPower( world, item, world.hero.pos, attack.direction );
            };
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                // The Ultimate Shield is stronger than any curse.
                if ( damage.amount > 0 && countUp( item, 2 ) && !hasArtifact( world, Artifact::ULTIMATE_SHIELD ) ) {
                    ++damage.amount;
                    reportPower( world, item, world.hero.pos, {}, true );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::BLACK_PEARL, Rarity::RARE, gettext_noop( "Black Pearl" ), gettext_noop( "Cursed: +3 damage, but 2 less maximum health." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) {
                stats.damage += 3;
                stats.maxHp = std::max( 1, stats.maxHp - 2 );
            };
        }
        {
            ItemInfo & info = add( Artifact::WHITE_PEARL, Rarity::RARE, gettext_noop( "White Pearl" ),
                                   gettext_noop( "Every cleared room heals 1 health, and at full health you deal 2 more damage." ) );

            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.hero.hp >= world.hero.maxHp ) {
                    attack.damage += 2;
                    reportPower( world, item, world.hero.pos );
                }
            };
            info.onRoomCleared = []( World & world, OwnedItem & item ) {
                if ( world.hero.hp < world.hero.maxHp ) {
                    reportPower( world, item, world.hero.pos );
                    world.heal( world.hero, 1 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ENDLESS_SACK_GOLD, Rarity::RARE, gettext_noop( "Endless Sack of Gold" ),
                                   gettext_noop( "Money is power: +1 damage for every 50 gold you carry, up to 4." ) );
            info.onPickup = []( World & world, OwnedItem & /* unused */ ) { world.addGold( 20, world.hero.pos ); };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                if ( world.gold >= 50 ) {
                    attack.damage += std::min( world.gold / 50, 4 );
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
                                   gettext_noop( "Killed enemies explode: 3 damage to everyone within 2 tiles, except you." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( !isChainTooLong( damage ) ) {
                    reportPower( world, item, target.pos );
                    world.explode( target.pos, 2, makeDamage( 3, Element::FIRE, damage.depth ), false );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::GOLD_WATCH, Rarity::RARE, gettext_noop( "Gold Watch" ),
                                   gettext_noop( "Every 3rd attack stops time: all enemies you see lose 1 turn." ) );

            // The time stops after the attack, otherwise it would be wasted on those who die.
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & /* unused */ ) { ++item.counter; };
            info.onTurn = []( World & world, OwnedItem & item ) {
                if ( item.counter >= 3 ) {
                    item.counter = 0;
                    reportPower( world, item, world.hero.pos );
                    addStatusToAll( world, world.getVisibleEnemies(), Status::STUN, 1 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::HOLY_PENDANT, Rarity::RARE, gettext_noop( "Holy Pendant" ),
                                   gettext_noop( "Every 4th hit calls holy light: 3 damage to all enemies you see." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & /* unused */, const Damage & damage ) {
                if ( damage.element == Element::HOLY || isChainTooLong( damage ) || !countUp( item, 4 ) ) {
                    return;
                }

                reportPower( world, item, world.hero.pos );
                hurtAll( world, world.getVisibleEnemies(), makeDamage( 3, Element::HOLY, damage.depth ) );
            };
        }

        // ------------------------------------------------ Legendary items

        {
            ItemInfo & info = add( Artifact::FIRE_CLOAK, Rarity::LEGENDARY, gettext_noop( "Fire Cloak" ),
                                   gettext_noop( "Every 3rd turn everyone next to you burns for 2 turns. You cannot burn." ) );
            info.onHurt = stopBurning;
            info.onTurn = []( World & world, OwnedItem & item ) {
                world.hero[Status::BURNING] = 0;

                // The fire waits for somebody to burn.
                item.counter = std::min( item.counter + 1, 3 );

                const std::vector<Actor *> enemies = world.getEnemiesAround( world.hero.pos, 1 );
                if ( item.counter < 3 || getIds( enemies ).empty() ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );
                addStatusToAll( world, enemies, Status::BURNING, 2 );
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_SWORD, Rarity::LEGENDARY, gettext_noop( "Ultimate Sword" ),
                                   gettext_noop( "+2 damage, and your attacks also hit 2 tiles behind the enemy." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.damage += 2; };
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                attack.reach += 2;
                attack.pierce += 2;
                reportPower( world, item, world.hero.pos, attack.direction );
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_CLOAK, Rarity::LEGENDARY, gettext_noop( "Ultimate Cloak" ),
                                   gettext_noop( "It stops a hit completely and is ready again after 15 turns." ) );
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter = std::max( 0, item.counter - 1 ); };
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                if ( damage.amount > 0 && item.counter == 0 ) {
                    damage.amount = 0;
                    item.counter = 15;
                    reportPower( world, item, world.hero.pos );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_WAND, Rarity::LEGENDARY, gettext_noop( "Ultimate Wand" ),
                                   gettext_noop( "Your ability is ready 3 times faster, and using it protects you from 1 damage." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.abilityCooldown = std::max( 2, ( stats.abilityCooldown + 2 ) / 3 ); };
            info.onAbility = []( World & world, OwnedItem & item ) {
                if ( world.shield == 0 ) {
                    ++world.shield;
                    reportPower( world, item, world.hero.pos );
                }
            };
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
                                   gettext_noop( "Every attack also shoots 2 bolts that find the nearest enemies, 2 damage each." ) );

            // The bolts fly after the attack, otherwise they would hit those who are going to die anyway.
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & /* unused */ ) { ++item.counter; };
            info.onTurn = []( World & world, OwnedItem & item ) {
                if ( item.counter == 0 ) {
                    return;
                }

                item.counter = 0;

                std::vector<Actor *> targets = world.getEnemiesAround( world.hero.pos, 6 );
                std::stable_sort( targets.begin(), targets.end(), [&world]( const Actor * left, const Actor * right ) {
                    return getDistance( world.hero.pos, left->pos ) < getDistance( world.hero.pos, right->pos );
                } );
                if ( targets.empty() ) {
                    return;
                }

                reportPower( world, item, world.hero.pos );

                // Both bolts hit the only enemy.
                for ( const Actor * target : { targets.front(), targets.size() > 1 ? targets[1] : targets.front() } ) {
                    if ( Actor * enemy = getEnemyById( world, target->id ); enemy != nullptr ) {
                        reportProjectile( world, world.hero.pos, enemy->pos, Projectile::MAGIC );
                        world.hurt( *enemy, makeDamage( 2, Element::HOLY, 0, getDirection( world.hero.pos, enemy->pos ) ) );
                    }
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_CROWN, Rarity::LEGENDARY, gettext_noop( "Ultimate Crown" ),
                                   gettext_noop( "Every 3rd hit makes the enemy join you for good and become stronger." ) );

            info.onTurn = trainAllies;
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) || !isEnemy( target ) || target.isBoss || !countUp( item, 3 ) ) {
                    return;
                }

                reportPower( world, item, target.pos );
                world.addStatus( target, Status::CHARM, 10 );

                if ( countAllies( world ) < maxAllies ) {
                    target.isAlly = true;
                    world.heal( target, target.maxHp );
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
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                ++attack.repeats;
                reportPower( world, item, world.hero.pos, attack.direction );
            };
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

                reportPower( world, item, world.hero.pos, attack.direction );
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
                                   gettext_noop( "Every 3rd turn time stops for all enemies you see, and they take 1 more damage." ) );
            info.onTurn = []( World & world, OwnedItem & item ) {
                const std::vector<Actor *> enemies = world.getVisibleEnemies();
                item.counter = std::min( item.counter + 1, 3 );
                if ( item.counter < 3 || getIds( enemies ).empty() ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );
                addStatusToAll( world, enemies, Status::STUN, 1 );
                addStatusToAll( world, enemies, Status::MARK, 2 );
            };
        }
        {
            ItemInfo & info = add( Artifact::FOREMOST_SCROLL, Rarity::LEGENDARY, gettext_noop( "Foremost Scroll" ),
                                   gettext_noop( "Everything you hit explodes and hurts everyone around, except you." ) );
            info.onAttack = []( World & world, OwnedItem & item, Attack & attack ) {
                ++attack.explosionRadius;
                reportPower( world, item, world.hero.pos + attack.direction );
            };
        }

        // ------------------------------------------------ Items which change the way to play

        {
            ItemInfo & info = add( Artifact::RABBIT_FOOT, Rarity::COMMON, gettext_noop( "Lucky Rabbit's Foot" ),
                                   gettext_noop( "Step out of an attack and the attacker stumbles: it loses 2 turns and takes 1 more damage." ) );
            info.onStep = []( World & world, OwnedItem & item, const Pos & from ) {
                const auto isTarget = []( const Actor & enemy, const Pos & pos ) {
                    return std::find( enemy.intent.tiles.begin(), enemy.intent.tiles.end(), pos ) != enemy.intent.tiles.end();
                };

                for ( Actor & enemy : world.enemies ) {
                    if ( isEnemy( enemy ) && enemy.intent.type == IntentType::ATTACK && isTarget( enemy, from ) && !isTarget( enemy, world.hero.pos ) ) {
                        reportPower( world, item, enemy.pos );
                        world.addStatus( enemy, Status::STUN, 2 );
                        world.addStatus( enemy, Status::MARK, 3 );
                    }
                }
            };
        }
        {
            ItemInfo & info
                = add( Artifact::ARMORED_GAUNTLETS, Rarity::COMMON, gettext_noop( "Armored Gauntlets" ),
                       gettext_noop( "Step towards an enemy within 5 tiles: a chain pulls it to you and stuns it. Big ones pull you. Ready again after 3 turns." ) );
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter = std::max( 0, item.counter - 1 ); };
            info.onStep = []( World & world, OwnedItem & item, const Pos & from ) {
                if ( item.counter > 0 ) {
                    return;
                }

                const Pos direction = world.hero.pos - from;
                Actor * target = world.findTarget( world.hero.pos, direction, 5, true );
                if ( target == nullptr || !isEnemy( *target ) || getDistance( world.hero.pos, target->pos ) < 2 || !world.floor.at( target->pos ).isVisible ) {
                    return;
                }

                // The current turn is also counted.
                item.counter = 4;
                const int32_t id = target->id;
                reportPower( world, item, target->pos, direction );

                if ( target->isHeavy || target->isBoss ) {
                    const Pos place = target->pos - direction;
                    const TileType type = world.floor.at( place ).type;
                    if ( type != TileType::STAIRS && type != TileType::CHASM ) {
                        world.moveActor( world.hero, place, 1 );
                    }
                }
                else {
                    world.push( *target, direction * -1, getDistance( world.hero.pos, target->pos ) - 1, 1 );
                }

                target = getEnemyById( world, id );
                if ( target != nullptr ) {
                    world.addStatus( *target, Status::STUN, 1 );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::DEFENDER_HELM, Rarity::COMMON, gettext_noop( "Defender Helm" ),
                                   gettext_noop( "A shot that would hit you flies back and deals double damage to the shooter. Ready again after 5 turns." ) );
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter = std::max( 0, item.counter - 1 ); };
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                Actor * enemy = getEnemyById( world, damage.sourceId );
                if ( damage.amount <= 0 || enemy == nullptr || item.counter > 0 || isChainTooLong( damage ) || getRange( world.hero.pos, enemy->pos ) < 2 ) {
                    return;
                }

                item.counter = 5;
                const int32_t amount = damage.amount * 2;
                damage.amount = 0;
                reportPower( world, item, world.hero.pos );
                reportProjectile( world, world.hero.pos, enemy->pos, Projectile::MAGIC );
                world.hurt( *enemy, makeDamage( amount, damage.element, damage.depth, getDirection( world.hero.pos, enemy->pos ) ) );
            };
        }
        {
            ItemInfo & info = add( Artifact::PENDANT_FREE_WILL, Rarity::COMMON, gettext_noop( "Pendant of Free Will" ),
                                   gettext_noop( "Whoever hurts you swaps places with you and loses a turn. The blows of its friends hit it instead of you." ) );
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                Actor * enemy = getEnemyById( world, damage.sourceId );
                if ( damage.amount <= 0 || enemy == nullptr || !swapPlaces( world, *enemy ) ) {
                    return;
                }

                reportPower( world, item, enemy->pos );
                world.addStatus( *enemy, Status::STUN, 1 );
            };
        }
        {
            ItemInfo & info = add( Artifact::SERENITY_PENDANT, Rarity::RARE, gettext_noop( "Serenity Pendant" ),
                                   gettext_noop( "Wait for a blow and it is stopped: the attacker takes 4 damage and loses a turn. Works once per turn." ) );

            // The counter: 1 means that the hero did something in this turn, 2 means that he waits.
            info.onStep = []( World & /* unused */, OwnedItem & item, const Pos & /* unused */ ) { item.counter = 1; };
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & /* unused */ ) { item.counter = 1; };
            info.onAbility = []( World & /* unused */, OwnedItem & item ) { item.counter = 1; };
            info.onTurn = []( World & /* unused */, OwnedItem & item ) { item.counter = item.counter == 1 ? 0 : 2; };
            info.onHurt = []( World & world, OwnedItem & item, Damage & damage ) {
                Actor * enemy = getEnemyById( world, damage.sourceId );
                if ( damage.amount <= 0 || enemy == nullptr || item.counter != 2 || isChainTooLong( damage ) ) {
                    return;
                }

                item.counter = 0;
                damage.amount = 0;
                reportPower( world, item, world.hero.pos );
                world.addStatus( *enemy, Status::STUN, 1 );
                world.hurt( *enemy, makeDamage( 4, Element::PHYSICAL, damage.depth, damage.direction * -1 ) );
            };
        }
        {
            ItemInfo & info = add( Artifact::ARCANE_NECKLACE, Rarity::RARE, gettext_noop( "Arcane Necklace" ),
                                   gettext_noop( "Your shadow walks 2 steps behind you. It repeats every attack from its place, up to 4 tiles far." ) );
            info.hasShadow = true;

            // The place between the shadow and the hero is kept in the counter.
            info.onPickup = []( World & world, OwnedItem & item ) { item.counter = packPos( world.hero.pos ); };
            info.onNewFloor = []( World & world, OwnedItem & item ) {
                item.pos = world.hero.pos;
                item.counter = packPos( world.hero.pos );
            };
            info.onStep = []( World & /* unused */, OwnedItem & item, const Pos & from ) {
                item.pos = unpackPos( item.counter );
                item.counter = packPos( from );
            };
            info.onAttackReady = []( World & world, OwnedItem & item, Attack & attack ) {
                const Actor * target = world.findTarget( item.pos, attack.direction, 4, true );
                if ( target != nullptr && isEnemy( *target ) ) {
                    reportPower( world, item, item.pos, attack.direction );
                    shoot( world, item.pos, attack.direction, 4, Projectile::MAGIC, makeDamage( attack.damage, attack.element, attack.depth ) );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::STATESMAN_QUILL, Rarity::RARE, gettext_noop( "Statesman's Quill" ),
                                   gettext_noop( "Gold is blood: every 40 gold you find heals 1 health, and in shops 1 health pays for 40 missing gold." ) );
            info.onPickup = []( World & world, OwnedItem & item ) { item.counter = world.run.goldCollected; };
            info.onTurn = []( World & world, OwnedItem & item ) {
                const int32_t healing = ( world.run.goldCollected - item.counter ) / 40;
                if ( healing > 0 ) {
                    item.counter += healing * 40;
                    if ( world.hero.hp < world.hero.maxHp ) {
                        reportPower( world, item, world.hero.pos );
                        world.heal( world.hero, healing );
                    }
                }
            };
            info.onPoor = []( World & world, OwnedItem & item, const int32_t missingGold ) {
                const int32_t price = ( missingGold + 39 ) / 40;
                if ( price >= world.hero.hp ) {
                    return false;
                }

                reportPower( world, item, world.hero.pos );
                world.hero.hp -= price;
                world.run.damageTaken += price;

                Event event;
                event.type = EventType::HIT;
                event.actorId = heroId;
                event.monsterId = world.hero.monsterId;
                event.from = world.hero.pos;
                event.to = world.hero.pos;
                event.value = price;
                world.addEvent( std::move( event ) );
                return true;
            };
        }
        {
            ItemInfo & info = add( Artifact::EVIL_EYE, Rarity::RARE, gettext_noop( "Evil Eye" ),
                                   gettext_noop( "All bombs run after the nearest enemy and spare you. You get 2 bombs, and 1 more for every cleared room." ) );
            info.onPickup = []( World & world, OwnedItem & item ) { giveBombs( world, item, 2 ); };
            info.onRoomCleared = []( World & world, OwnedItem & item ) { giveBombs( world, item, 1 ); };
            info.onTurn = []( World & world, OwnedItem & item ) {
                for ( size_t i = 0; i < world.bombs.size(); ) {
                    Bomb & bomb = world.bombs[i];
                    if ( bomb.isKeg ) {
                        ++i;
                        continue;
                    }

                    bomb.from = bomb.pos;

                    // Bombs walk like any other creature.
                    Actor walker;
                    walker.pos = bomb.pos;

                    const Actor * target = world.getNearestEnemy( bomb.pos, 9 );
                    for ( int32_t step = 0; step < 3 && target != nullptr && getRange( walker.pos, target->pos ) > 1; ++step ) {
                        const Pos next = walker.pos + world.getStepTowards( walker, target->pos );
                        if ( !world.isFree( next, walker ) ) {
                            break;
                        }
                        walker.pos = next;
                    }
                    bomb.pos = walker.pos;

                    if ( target == nullptr || getRange( bomb.pos, target->pos ) > 1 ) {
                        ++i;
                        continue;
                    }

                    const Bomb exploded = bomb;
                    world.bombs.erase( world.bombs.begin() + static_cast<std::ptrdiff_t>( i ) );
                    reportPower( world, item, exploded.pos );
                    world.explode( exploded.pos, exploded.radius, makeDamage( exploded.damage, Element::FIRE, 0 ), false );
                }
            };
        }
        {
            ItemInfo & info
                = add( Artifact::WAND_NEGATION, Rarity::RARE, gettext_noop( "Wand of Negation" ),
                       gettext_noop( "Your attacks burn, poison or curse. Two different troubles of one enemy explode: 5 damage to it and everyone next to it." ) );
            info.onHit = []( World & world, OwnedItem & /* unused */, Actor & target, const Damage & damage ) {
                if ( damage.depth == 0 && isEnemy( target ) ) {
                    constexpr std::array<Status, 3> troubles{ Status::BURNING, Status::POISON, Status::MARK };
                    world.addStatus( target, troubles[static_cast<size_t>( world.random( 0, 2 ) )], 4 );
                }
            };
            info.onTurn = []( World & world, OwnedItem & item ) {
                constexpr std::array<Status, 4> troubles{ Status::BURNING, Status::POISON, Status::FROZEN, Status::MARK };

                for ( const int32_t id : getIds( world.getVisibleEnemies() ) ) {
                    Actor * enemy = getEnemyById( world, id );
                    if ( enemy == nullptr || std::count_if( troubles.begin(), troubles.end(), [enemy]( const Status status ) { return enemy->has( status ); } ) < 2 ) {
                        continue;
                    }

                    for ( const Status status : troubles ) {
                        ( *enemy )[status] = 0;
                    }

                    reportPower( world, item, enemy->pos );
                    world.explode( enemy->pos, 1, makeDamage( 5, Element::LIGHTNING, 0 ), false );
                }
            };
        }
        {
            ItemInfo & info = add( Artifact::ULTIMATE_BOOK, Rarity::LEGENDARY, gettext_noop( "Ultimate Book" ),
                                   gettext_noop( "Every 5th kill calls falling stars: each enemy you see is hit by an explosion of 6 damage." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & /* unused */, const Damage & damage ) {
                if ( isChainTooLong( damage ) || !countUp( item, 5 ) ) {
                    return;
                }

                for ( const int32_t id : getIds( world.getVisibleEnemies() ) ) {
                    if ( const Actor * enemy = getEnemyById( world, id ); enemy != nullptr ) {
                        reportPower( world, item, enemy->pos );
                        world.explode( enemy->pos, 1, makeDamage( 6, Element::FIRE, damage.depth ), false );
                    }
                }
            };
        }

        // ------------------------------------------------ Families

        using FamilyMember = std::pair<int32_t, Family>;
        for ( const auto & [artifactId, family] : { FamilyMember{ Artifact::ENDLESS_CORD_WOOD, Family::FIRE },
                                                    { Artifact::EVERHOT_LAVA_ROCK, Family::FIRE },
                                                    { Artifact::DRAGON_SWORD, Family::FIRE },
                                                    { Artifact::ENDLESS_POUCH_SULFUR, Family::FIRE },
                                                    { Artifact::FIRE_CLOAK, Family::FIRE },
                                                    { Artifact::FOREMOST_SCROLL, Family::FIRE },
                                                    { Artifact::EVIL_EYE, Family::FIRE },
                                                    { Artifact::ULTIMATE_BOOK, Family::FIRE },
                                                    { Artifact::KINETIC_PENDANT, Family::STORM },
                                                    { Artifact::NOMAD_BOOTS_MOBILITY, Family::STORM },
                                                    { Artifact::TRAVELER_BOOTS_MOBILITY, Family::STORM },
                                                    { Artifact::THUNDER_MACE, Family::STORM },
                                                    { Artifact::CASTER_BRACELET, Family::STORM },
                                                    { Artifact::LIGHTNING_ROD, Family::STORM },
                                                    { Artifact::ULTIMATE_STAFF, Family::STORM },
                                                    { Artifact::BOOK_ELEMENTS, Family::STORM },
                                                    { Artifact::WAND_NEGATION, Family::STORM },
                                                    { Artifact::ENDLESS_POUCH_GEMS, Family::ICE },
                                                    { Artifact::STEALTH_SHIELD, Family::ICE },
                                                    { Artifact::ENDLESS_POUCH_CRYSTAL, Family::ICE },
                                                    { Artifact::EVERCOLD_ICICLE, Family::ICE },
                                                    { Artifact::WHITE_PEARL, Family::ICE },
                                                    { Artifact::GOLD_WATCH, Family::ICE },
                                                    { Artifact::ENCHANTED_HOURGLASS, Family::ICE },
                                                    { Artifact::SERENITY_PENDANT, Family::ICE },
                                                    { Artifact::PENDANT_FREE_WILL, Family::ICE },
                                                    { Artifact::SNAKE_RING, Family::DEATH },
                                                    { Artifact::WITCHES_BROACH, Family::DEATH },
                                                    { Artifact::HIDEOUS_MASK, Family::DEATH },
                                                    { Artifact::PENDANT_DEATH, Family::DEATH },
                                                    { Artifact::SKULLCAP, Family::DEATH },
                                                    { Artifact::FIZBIN_MISFORTUNE, Family::DEATH },
                                                    { Artifact::BLACK_PEARL, Family::DEATH },
                                                    { Artifact::ANKH, Family::DEATH },
                                                    { Artifact::ARCANE_NECKLACE, Family::DEATH },
                                                    { Artifact::GOLDEN_HORSESHOE, Family::GOLD },
                                                    { Artifact::GAMBLER_LUCKY_COIN, Family::GOLD },
                                                    { Artifact::FOUR_LEAF_CLOVER, Family::GOLD },
                                                    { Artifact::ENDLESS_SACK_GOLD, Family::GOLD },
                                                    { Artifact::TAX_LIEN, Family::GOLD },
                                                    { Artifact::GOLDEN_GOOSE, Family::GOLD },
                                                    { Artifact::RABBIT_FOOT, Family::GOLD },
                                                    { Artifact::STATESMAN_QUILL, Family::GOLD },
                                                    { Artifact::GIANT_FLAIL, Family::DRAGON },
                                                    { Artifact::MEDAL_COURAGE, Family::DRAGON },
                                                    { Artifact::SPIKED_SHIELD, Family::DRAGON },
                                                    { Artifact::POWER_AXE, Family::DRAGON },
                                                    { Artifact::ULTIMATE_SWORD, Family::DRAGON },
                                                    { Artifact::ULTIMATE_CLOAK, Family::DRAGON },
                                                    { Artifact::ARMORED_GAUNTLETS, Family::DRAGON },
                                                    { Artifact::DEFENDER_HELM, Family::DRAGON },
                                                    { Artifact::ULTIMATE_SHIELD, Family::DRAGON } } ) {
            findArtifact( items, artifactId ).family = family;
        }

        // ------------------------------------------------ Transformations. They must be the last ones.

        const auto addTransformation = [&add]( const int32_t artifactId, const Family family, const char * name, const char * description ) -> ItemInfo & {
            ItemInfo & info = add( artifactId, Rarity::LEGENDARY, name, description );
            info.family = family;
            info.isTransformation = true;
            info.onPickup = []( World & world, OwnedItem & item ) {
                reportPower( world, item, world.hero.pos );
                world.addFloatingText( world.hero.pos, _( "You transform!" ) );
            };
            return info;
        };

        {
            ItemInfo & info = addTransformation(
                Artifact::ELEMENTAL_RING, Family::FIRE, gettext_noop( "Phoenix" ),
                gettext_noop( "You fly and cannot burn. Once on every floor you rise from the ashes with a quarter of your health, and the explosion deals 8 damage." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) { stats.isFlying = true; };
            info.onHurt = stopBurning;
            info.onTurn = []( World & world, OwnedItem & /* unused */ ) { world.hero[Status::BURNING] = 0; };
            info.onNewFloor = []( World & /* unused */, OwnedItem & item ) { item.counter = 0; };
            info.onDeath = []( World & world, OwnedItem & item ) {
                if ( item.counter != 0 ) {
                    return false;
                }

                item.counter = 1;
                world.hero.hp = ( world.hero.maxHp + 3 ) / 4;
                reportPower( world, item, world.hero.pos );
                world.explode( world.hero.pos, 3, makeDamage( 8, Element::FIRE, 0 ), false );
                return true;
            };
        }
        {
            ItemInfo & info = addTransformation( Artifact::LIGHTNING_HELM, Family::STORM, gettext_noop( "Storm Lord" ),
                                                 gettext_noop( "Every 3rd turn lightning jumps from you to 2 enemies within 4 tiles, 2 damage each." ) );
            info.onTurn = []( World & world, OwnedItem & item ) {
                // The lightning waits for somebody to hit.
                item.counter = std::min( item.counter + 1, 3 );
                if ( item.counter < 3 || getIds( world.getEnemiesAround( world.hero.pos, 4 ) ).empty() ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );
                world.chainLightning( world.hero.pos, 2, makeDamage( 2, Element::LIGHTNING, 0 ) );
            };
        }
        {
            ItemInfo & info = addTransformation( Artifact::ICE_CLOAK, Family::ICE, gettext_noop( "Frost King" ),
                                                 gettext_noop( "Every 5th turn a wave of cold hurts everyone within 2 tiles for 2 damage and freezes them." ) );
            info.onTurn = []( World & world, OwnedItem & item ) {
                item.counter = std::min( item.counter + 1, 5 );

                const std::vector<Actor *> enemies = world.getEnemiesAround( world.hero.pos, 2 );
                if ( item.counter < 5 || getIds( enemies ).empty() ) {
                    return;
                }

                item.counter = 0;
                reportPower( world, item, world.hero.pos );
                hurtAll( world, enemies, makeDamage( 2, Element::ICE, 0 ) );
                addStatusToAll( world, enemies, Status::FROZEN, 2 );
            };
        }
        {
            ItemInfo & info = addTransformation( Artifact::SPIKED_HELM, Family::DEATH, gettext_noop( "Lich" ),
                                                 gettext_noop( "The souls of the dead hunt the nearest enemy for 4 damage. Every 4th soul will stop 1 damage to you." ) );
            info.onKill = []( World & world, OwnedItem & item, const Actor & target, const Damage & damage ) {
                if ( countUp( item, 4 ) && world.shield < 3 ) {
                    ++world.shield;
                    reportPower( world, item, world.hero.pos );
                }

                const Actor * next = world.getNearestEnemy( target.pos, 6, target.id );
                if ( isChainTooLong( damage ) || next == nullptr ) {
                    return;
                }

                const Pos from = target.pos;
                reportPower( world, item, from );
                reportProjectile( world, from, next->pos, Projectile::MAGIC );
                if ( Actor * enemy = getEnemyById( world, next->id ); enemy != nullptr ) {
                    world.hurt( *enemy, makeDamage( 4, Element::HOLY, damage.depth, getDirection( from, enemy->pos ) ) );
                }
            };
        }
        {
            ItemInfo & info = addTransformation( Artifact::ENDLESS_BAG_GOLD, Family::GOLD, gettext_noop( "King Midas" ),
                                                 gettext_noop( "Every 6th hit turns the enemy into gold: it dies at once and leaves 10 gold. Bosses lose 10 health." ) );
            info.onHit = []( World & world, OwnedItem & item, Actor & target, const Damage & damage ) {
                if ( isChainTooLong( damage ) || !isEnemy( target ) || !countUp( item, 6 ) ) {
                    return;
                }

                const Pos pos = target.pos;
                reportPower( world, item, pos );
                if ( !target.isBoss ) {
                    world.addGold( 10, pos );
                }
                world.hurt( target, makeDamage( target.isBoss ? 10 : 999, Element::HOLY, damage.depth ) );
            };
        }
        {
            ItemInfo & info = addTransformation( Artifact::DIVINE_BREASTPLATE, Family::DRAGON, gettext_noop( "Dragon" ),
                                                 gettext_noop( "You are a real dragon: you fly, and every attack breathes fire 5 tiles far for 4 damage." ) );
            info.updateStats = []( HeroStats & stats, const World & /* unused */ ) {
                stats.isFlying = true;
                stats.monsterId = Monster::RED_DRAGON;
            };
            // The same fire as from the Dragon Sword but without waiting.
            info.onAttack = []( World & /* unused */, OwnedItem & item, Attack & /* unused */ ) { item.counter = 2; };
            info.onTurn = findArtifact( items, Artifact::DRAGON_SWORD ).onTurn;
        }

        return items;
    }

    bool isAvailable( const World & world, const ItemInfo & info )
    {
        if ( info.isTransformation || world.hasItem( info.id ) || std::find( world.lockedItems.begin(), world.lockedItems.end(), info.id ) != world.lockedItems.end() ) {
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

            const int32_t count
                = static_cast<int32_t>( std::count_if( getItems().begin(), getItems().end(), []( const ItemInfo & info ) { return !info.isTransformation; } ) );
            return world.random( 1, count );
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

    const char * getFamilyName( const Family family )
    {
        switch ( family ) {
        case Family::FIRE:
            return gettext_noop( "Fire" );
        case Family::STORM:
            return gettext_noop( "Storm" );
        case Family::ICE:
            return gettext_noop( "Ice" );
        case Family::DEATH:
            return gettext_noop( "Death" );
        case Family::GOLD:
            return gettext_noop( "Gold" );
        case Family::DRAGON:
            return gettext_noop( "Dragon" );
        default:
            return "";
        }
    }

    int32_t countFamily( const World & world, const Family family )
    {
        return static_cast<int32_t>( std::count_if( world.items.begin(), world.items.end(), [family]( const OwnedItem & item ) {
            const ItemInfo & info = getItem( item.itemId );
            return info.family == family && !info.isTransformation;
        } ) );
    }

    int32_t getTransformation( const Family family )
    {
        for ( const ItemInfo & info : getItems() ) {
            if ( info.isTransformation && info.family == family ) {
                return info.id;
            }
        }

        return 0;
    }
}
