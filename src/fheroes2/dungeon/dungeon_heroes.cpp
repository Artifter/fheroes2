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

#include "dungeon_heroes.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>

#include "dungeon_enemies.h"
#include "monster.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // The hero runs forward until something stops him. Returns the number of tiles.
    int32_t dash( World & world, const Pos & direction, const int32_t distance )
    {
        const Pos from = world.hero.pos;
        Pos to = from;

        for ( int32_t i = 0; i < distance; ++i ) {
            const Pos next = to + direction;
            // Stairs are not a place to run through by accident.
            if ( !world.isFree( next, world.hero ) || world.floor.at( next ).type == TileType::STAIRS ) {
                break;
            }
            to = next;
        }

        if ( to != from ) {
            world.moveActor( world.hero, to, 1 );
        }

        return getDistance( from, to );
    }

    bool charge( World & world, const Pos & direction )
    {
        const int32_t distance = dash( world, direction, 5 );
        const Actor * target = world.findTarget( world.hero.pos, direction, world.stats.reach, true );

        if ( target == nullptr ) {
            return distance > 0;
        }

        world.nextStep();

        Attack attack = world.makeAttack( direction );
        attack.damage += 2;
        attack.push += 3;
        attack.statuses.emplace_back( Status::STUN, 1 );
        world.attack( attack );

        return true;
    }

    int32_t getWolfKind()
    {
        const std::vector<EnemyInfo> & kinds = getEnemies();
        const auto iter = std::find_if( kinds.begin(), kinds.end(), []( const EnemyInfo & info ) { return info.monsterId == Monster::WOLF; } );
        return iter == kinds.end() ? -1 : iter->kind;
    }

    bool howl( World & world, const Pos & /* direction */ )
    {
        constexpr int32_t packSize{ 2 };
        static const int32_t wolfKind = getWolfKind();

        const std::vector<Actor *> targets = world.getEnemiesAround( world.hero.pos, 5 );

        int32_t wolves = 0;
        bool isAnyoneHurt = false;
        for ( Actor & actor : world.enemies ) {
            if ( actor.isAlly && actor.isAlive() && actor.kind == wolfKind ) {
                ++wolves;
                isAnyoneHurt = isAnyoneHurt || actor.hp < actor.maxHp;
            }
        }

        if ( targets.empty() && wolves >= packSize && !isAnyoneHurt ) {
            return false;
        }

        for ( Actor * target : targets ) {
            world.addStatus( *target, Status::MARK, 6 );
        }

        for ( Actor & actor : world.enemies ) {
            if ( actor.isAlly && actor.isAlive() && actor.kind == wolfKind ) {
                world.heal( actor, actor.maxHp );
            }
        }

        if ( wolves < packSize && wolfKind >= 0 ) {
            world.spawnEnemy( wolfKind, world.hero.pos, true );
        }

        return true;
    }

    bool volley( World & world, const Pos & direction )
    {
        // At first away from those who are too close.
        if ( dash( world, direction * -1, 2 ) > 0 ) {
            world.hero.facing = direction;
            world.nextStep();
        }

        Attack attack = world.makeAttack( direction );
        attack.shootingRange = std::max( attack.shootingRange, 5 );

        for ( const Pos & other : directions8 ) {
            if ( other != direction && std::find( attack.extraDirections.begin(), attack.extraDirections.end(), other ) == attack.extraDirections.end() ) {
                attack.extraDirections.push_back( other );
            }
        }

        world.attack( attack );
        return true;
    }

    bool flyThrough( World & world, const Pos & direction )
    {
        // The farthest free place on the line, others are not obstacles for a bat.
        Pos to = world.hero.pos;
        Pos pos = world.hero.pos;

        for ( int32_t i = 0; i < 4; ++i ) {
            pos = pos + direction;
            if ( world.isOpaque( pos ) ) {
                break;
            }
            if ( world.isFree( pos, world.hero ) && world.floor.at( pos ).type != TileType::STAIRS ) {
                to = pos;
            }
        }

        const int32_t distance = getDistance( world.hero.pos, to );
        if ( distance == 0 ) {
            return false;
        }

        std::vector<Actor *> targets;
        pos = world.hero.pos;
        for ( int32_t i = 1; i < distance; ++i ) {
            pos = pos + direction;
            Actor * actor = world.getActorAt( pos );
            if ( actor != nullptr && World::isHostile( *actor ) ) {
                targets.push_back( actor );
            }
        }

        world.moveActor( world.hero, to, 1 );

        for ( Actor * target : targets ) {
            Damage damage;
            damage.amount = world.stats.damage + 1;
            damage.sourceId = heroId;
            damage.direction = direction;
            world.hurt( *target, damage );
            world.heal( world.hero, 1 );
        }

        return true;
    }

    bool shadowStep( World & world, const Pos & /* direction */ )
    {
        Actor * target = world.getNearestEnemy( world.hero.pos, 7 );
        if ( target == nullptr ) {
            return false;
        }

        // Behind the back at first, any other side if it is not possible.
        const Pos away = getDirection( world.hero.pos, target->pos );
        std::array<Pos, 5> sides{ away, directions4[0], directions4[1], directions4[2], directions4[3] };

        for ( const Pos & side : sides ) {
            const Pos place = target->pos + side;
            if ( place != world.hero.pos && !world.isFree( place, world.hero ) ) {
                continue;
            }

            world.teleport( world.hero, place );
            world.hero.facing = side * -1;
            world.nextStep();

            Attack attack = world.makeAttack( side * -1 );
            attack.shootingRange = 0;
            attack.damage += 1;
            attack.criticalChance = 100;
            world.attack( attack );
            return true;
        }

        return false;
    }

    bool blink( World & world, const Pos & direction )
    {
        const Pos from = world.hero.pos;

        Pos to = from;
        Pos pos = from;
        for ( int32_t i = 0; i < 4; ++i ) {
            pos = pos + direction;
            if ( world.isOpaque( pos ) ) {
                break;
            }
            if ( world.isFree( pos, world.hero ) && world.floor.at( pos ).type != TileType::STAIRS ) {
                to = pos;
            }
        }

        if ( to == from ) {
            return false;
        }

        world.teleport( world.hero, to );
        world.nextStep();

        Damage damage;
        damage.amount = world.stats.damage + 1;
        damage.element = Element::FIRE;
        damage.sourceId = heroId;
        world.explode( from, 1, damage, false );

        for ( const Pos & around : directions4 ) {
            world.addFire( from + around, 3 );
        }

        return true;
    }

    void drinkBlood( World & world, const Actor & /* target */ )
    {
        if ( world.chance( 25 ) ) {
            world.heal( world.hero, 1 );
        }
    }

    void stabInTheBack( World & world, Attack & attack )
    {
        const Actor * target = world.findTarget( world.hero.pos, attack.direction, attack.reach, true );
        if ( target != nullptr && ( !target->isAwake || target->has( Status::STUN ) || target->has( Status::FROZEN ) || target->facing == attack.direction ) ) {
            attack.criticalChance = 100;
        }
    }

    HeroStats makeStats( const int32_t maxHp, const int32_t damage, const int32_t abilityCooldown )
    {
        HeroStats stats;
        stats.maxHp = maxHp;
        stats.damage = damage;
        stats.abilityCooldown = abilityCooldown;
        return stats;
    }

    std::vector<HeroInfo> createHeroes()
    {
        std::vector<HeroInfo> heroes( static_cast<size_t>( HeroType::COUNT ) );

        {
            HeroInfo & info = heroes[static_cast<size_t>( HeroType::PIKEMAN )];
            info.type = HeroType::PIKEMAN;
            info.monsterIds = { Monster::PIKEMAN, Monster::VETERAN_PIKEMAN, Monster::CHAMPION };
            info.name = gettext_noop( "Pikeman" );
            info.attackDescription = gettext_noop( "The long pike hits 2 tiles in a line." );
            info.abilityName = gettext_noop( "Charge" );
            info.abilityDescription = gettext_noop( "Run up to 5 tiles and throw the enemy back. Walls and chasms do the rest." );
            info.stats = makeStats( 12, 1, 8 );
            info.stats.reach = 2;
            info.useAbility = charge;
        }
        {
            HeroInfo & info = heroes[static_cast<size_t>( HeroType::WOLF )];
            info.type = HeroType::WOLF;
            info.monsterIds = { Monster::WOLF, Monster::GRIFFIN, Monster::GREEN_DRAGON };
            info.name = gettext_noop( "Wolf" );
            info.attackDescription = gettext_noop( "Bites twice, so every item that works on a hit works twice." );
            info.abilityName = gettext_noop( "Howl" );
            info.abilityDescription = gettext_noop( "A wolf of your pack joins you, up to 2, and enemies within 5 tiles take 1 more damage for 6 turns." );
            info.stats = makeStats( 10, 1, 10 );
            info.useAbility = howl;
            info.onAttack = []( World & /* world */, Attack & attack ) { ++attack.repeats; };
        }
        {
            HeroInfo & info = heroes[static_cast<size_t>( HeroType::ELF )];
            info.type = HeroType::ELF;
            info.monsterIds = { Monster::ELF, Monster::GRAND_ELF, Monster::GREATER_DRUID };
            info.name = gettext_noop( "Elf" );
            info.attackDescription = gettext_noop( "Shoots arrows 6 tiles far, but has little health." );
            info.abilityName = gettext_noop( "Volley" );
            info.abilityDescription = gettext_noop( "Jump 2 tiles back and shoot in all 8 directions at once." );
            info.stats = makeStats( 9, 1, 7 );
            info.stats.shootingRange = 6;
            info.useAbility = volley;
        }
        {
            HeroInfo & info = heroes[static_cast<size_t>( HeroType::VAMPIRE )];
            info.type = HeroType::VAMPIRE;
            info.monsterIds = { Monster::VAMPIRE, Monster::VAMPIRE_LORD, Monster::BONE_DRAGON };
            info.name = gettext_noop( "Vampire" );
            info.attackDescription = gettext_noop( "Every kill has a 25% chance to restore 1 health." );
            info.abilityName = gettext_noop( "Bat Flight" );
            info.abilityDescription = gettext_noop( "Fly 4 tiles through enemies and drink 1 health from each." );
            info.stats = makeStats( 9, 1, 7 );
            info.useAbility = flyThrough;
            info.onKill = drinkBlood;
        }
        {
            HeroInfo & info = heroes[static_cast<size_t>( HeroType::ROGUE )];
            info.type = HeroType::ROGUE;
            info.monsterIds = { Monster::ROGUE, Monster::NOMAD, Monster::GENIE };
            info.name = gettext_noop( "Rogue" );
            info.attackDescription = gettext_noop( "Double damage from behind and to those who sleep or cannot move." );
            info.abilityName = gettext_noop( "Shadow Step" );
            info.abilityDescription = gettext_noop( "Appear behind the nearest enemy and stab it for double damage." );
            info.stats = makeStats( 9, 1, 6 );
            info.stats.dodgeChance = 15;
            info.stats.criticalChance = 15;
            info.useAbility = shadowStep;
            info.onAttack = stabInTheBack;
        }
        {
            HeroInfo & info = heroes[static_cast<size_t>( HeroType::MAGE )];
            info.type = HeroType::MAGE;
            info.monsterIds = { Monster::MAGE, Monster::ARCHMAGE, Monster::TITAN };
            info.name = gettext_noop( "Mage" );
            info.attackDescription = gettext_noop( "Shoots 5 tiles far and the magic jumps to 1 more enemy." );
            info.abilityName = gettext_noop( "Fire Blink" );
            info.abilityDescription = gettext_noop( "Teleport 4 tiles forward and leave an explosion behind." );
            info.stats = makeStats( 8, 1, 7 );
            info.stats.shootingRange = 5;
            info.useAbility = blink;
            info.onAttack = []( World & /* world */, Attack & attack ) { ++attack.bounces; };
        }

        return heroes;
    }
}

const std::vector<Dungeon::HeroInfo> & Dungeon::getHeroes()
{
    static const std::vector<HeroInfo> heroes = createHeroes();
    return heroes;
}

const Dungeon::HeroInfo & Dungeon::getHero( const HeroType type )
{
    const std::vector<HeroInfo> & heroes = getHeroes();
    assert( static_cast<size_t>( type ) < heroes.size() );

    return heroes[static_cast<size_t>( type )];
}
