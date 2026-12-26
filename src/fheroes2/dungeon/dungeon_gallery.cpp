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

#include "dungeon_gallery.h"

#include <algorithm>
#include <array>
#include <iterator>

#include "dungeon_canvas.h"
#include "dungeon_enemies.h"
#include "dungeon_heroes.h"
#include "dungeon_items.h"
#include "dungeon_map_rooms.h"
#include "dungeon_selftest.h"
#include "translations.h"

// Texts are not translated, see dungeon_dev.cpp.
namespace
{
    using namespace Dungeon;

    constexpr int32_t roomWidth{ 13 };
    constexpr int32_t roomHeight{ 9 };

    constexpr double turnDuration{ 700 };

    constexpr Pos right{ 1, 0 };
    constexpr Pos left{ -1, 0 };

    // Somebody strong who waits for his fate.
    int32_t addDummy( World & world, const int32_t kind, const Pos & offset, const int32_t health = 90 )
    {
        Actor actor = makeEnemy( kind, world.depth );
        actor.pos = world.hero.pos + offset;
        actor.facing = getDirection( actor.pos, world.hero.pos );
        actor.maxHp = std::max( health, 1 );
        actor.hp = actor.maxHp;
        actor.isAwake = true;
        world.addEnemy( actor );
        world.finishChanges();
        return world.enemies.back().id;
    }

    // The first ordinary creature which does not fly and can be pushed.
    int32_t getUsualKind( const int32_t number )
    {
        std::vector<int32_t> kinds;
        for ( const EnemyInfo & info : getEnemies() ) {
            if ( !info.isBoss && !info.isFlying && !info.isGhost && !info.isHeavy && info.cost > 0 ) {
                kinds.push_back( info.kind );
            }
        }
        return kinds[static_cast<size_t>( number ) % kinds.size()];
    }

    Damage makeBlow( const int32_t amount, const Element element, const Pos & direction )
    {
        Damage damage;
        damage.amount = amount;
        damage.element = element;
        damage.sourceId = heroId;
        damage.direction = direction;
        // Artifacts do not answer to it.
        damage.depth = maxChainDepth;
        return damage;
    }

    void killAt( World & world, const Pos & pos, const Element element )
    {
        Actor * actor = world.getActorAt( pos );
        if ( actor != nullptr && actor->id != heroId ) {
            actor->isFireproof = false;
            world.hurt( *actor, makeBlow( 500, element, getDirection( world.hero.pos, pos ) ) );
        }
    }

    void showEvent( World & world, const EventType type, const Pos & to, const int32_t value = 0, const bool flag = false )
    {
        Event event;
        event.type = type;
        event.from = world.hero.pos;
        event.to = to;
        event.value = value;
        event.flag = flag;
        world.addEvent( std::move( event ) );
    }

    struct ElementName
    {
        Element element;
        const char * name;
    };

    constexpr std::array<ElementName, 6> elementNames{ { { Element::PHYSICAL, "Usual blow" },
                                                         { Element::FIRE, "Fire" },
                                                         { Element::ICE, "Ice" },
                                                         { Element::LIGHTNING, "Lightning" },
                                                         { Element::POISON, "Poison" },
                                                         { Element::HOLY, "Holy" } } };
}

namespace Dungeon
{
    Gallery::Gallery()
        : _world( std::make_unique<World>( HeroType::PIKEMAN, 1 ) )
        , _view( std::make_unique<View>( *_world ) )
        , _hud( std::make_unique<Hud>( *_world ) )
    {
        _makeScenes();
        play( 0 );
    }

    const char * Gallery::getGroupName( const Group group )
    {
        switch ( group ) {
        case Group::ARTIFACTS:
            return "Artifacts";
        case Group::DEATHS:
            return "Deaths";
        case Group::EXPLOSIONS:
            return "Explosions";
        case Group::STATUSES:
            return "Statuses";
        case Group::ABILITIES:
            return "Abilities";
        case Group::CREATURES:
            return "Creatures";
        case Group::HEROES:
            return "Heroes";
        case Group::FLOOR:
            return "Floor";
        case Group::OTHER:
            return "Other";
        default:
            break;
        }
        return "";
    }

    Gallery::Group Gallery::getGroup() const
    {
        return _scenes[static_cast<size_t>( _current )].group;
    }

    const std::string & Gallery::getName() const
    {
        return _scenes[static_cast<size_t>( _current )].name;
    }

    const std::string & Gallery::getText() const
    {
        return _scenes[static_cast<size_t>( _current )].text;
    }

    void Gallery::playGroup( const Group group )
    {
        const auto iter = std::find_if( _scenes.begin(), _scenes.end(), [group]( const Scene & scene ) { return scene.group == group; } );
        if ( iter != _scenes.end() ) {
            play( static_cast<int32_t>( std::distance( _scenes.begin(), iter ) ) );
        }
    }

    void Gallery::play( const int32_t index )
    {
        const int32_t count = getCount();
        _current = ( index % count + count ) % count;
        _time = 0;
        _clockTime = 0;
        _clockGroup = 0;
        _nextStep = 0;

        // Nothing stays from the previous animation.
        World & world = *_world;
        world.state = RunState::PLAYING;
        world.items.clear();
        world.heroType = HeroType::PIKEMAN;
        world.consumables = { 1, 1, 1 };
        world.gold = 30;
        world.shield = 0;
        world.combo = 0;
        world.bonusDamage = 0;
        world.sacrificedHealth = 0;
        world.abilityCooldown = 0;
        world.cheats.isImmortal = true;
        world.cheats.areEnemiesFrozen = true;
        world.updateStats();
        makeTestRoom( world, roomWidth, roomHeight );

        const Scene & scene = _scenes[static_cast<size_t>( _current )];
        if ( scene.prepare ) {
            scene.prepare( world );
        }
        world.hero.hp = world.hero.maxHp;
        world.finishChanges();
        world.takeEvents();

        _view->onNewFloor();
        _view->stopHeroMotion();
        _view->setTurnDuration( scene.isClockRunning ? turnDuration : 0 );
        _hud = std::make_unique<Hud>( *_world );
        _isNameHidden = false;
    }

    void Gallery::draw( const double time )
    {
        constexpr double longTime{ 60000 };
        constexpr Pos nowhere{ -1, -1 };

        _view->draw( getFrame(), getCanvasScale(), time );
        if ( !_isNameHidden ) {
            // This picture is not shown.
            _hud->draw( getCanvas(), longTime, nowhere );
            _isNameHidden = true;
        }

        grabScreen();
        _hud->draw( getCanvas(), time, nowhere );
    }

    void Gallery::_showEvents()
    {
        const std::vector<Event> events = _world->takeEvents();
        _view->addEvents( events );
        _hud->addEvents( events );
    }

    bool Gallery::update( const double time )
    {
        const Scene & scene = _scenes[static_cast<size_t>( _current )];
        _time += time;

        for ( ; _nextStep < scene.steps.size() && scene.steps[_nextStep].time <= _time; ++_nextStep ) {
            scene.steps[_nextStep].action( *_world );
            _world->finishChanges();
            _showEvents();
        }

        if ( scene.isClockRunning && _world->state == RunState::PLAYING ) {
            _clockTime += time;
            while ( _clockTime >= turnDuration / clockGroupCount ) {
                _clockTime -= turnDuration / clockGroupCount;
                _world->act( { ActionType::CLOCK, {}, _clockGroup } );
                _clockGroup = ( _clockGroup + 1 ) % clockGroupCount;
                _showEvents();
            }
        }

        if ( _time < scene.duration ) {
            return false;
        }

        play( isAutomatic ? _current + 1 : _current );
        return isAutomatic;
    }

    Gallery::Scene & Gallery::_add( const Group group, std::string name, std::string text, const double duration )
    {
        _scenes.emplace_back();
        Scene & scene = _scenes.back();
        scene.group = group;
        scene.name = std::move( name );
        scene.text = std::move( text );
        scene.duration = duration;
        return scene;
    }

    void Gallery::_makeScenes()
    {
        // ---------------- Real attacks with the artifact and then its own effect: on an enemy and on the hero.
        for ( const ItemInfo & info : getItems() ) {
            Scene & scene = _add( Group::ARTIFACTS, _( info.name ), _( info.description ), 4600 );
            scene.prepare = [itemId = info.id]( World & world ) {
                world.addItem( itemId );
                addDummy( world, getUsualKind( 0 ), { 1, 0 } );
                addDummy( world, getUsualKind( 1 ), { 2, 1 } );
                addDummy( world, getUsualKind( 2 ), { 3, 0 } );
            };
            const auto attack = []( World & world ) { world.act( { ActionType::MOVE, right, 0, true } ); };
            const auto power = [itemId = info.id]( World & world, const bool isOnEnemy ) {
                Event event;
                event.type = EventType::ITEM_POWER;
                event.itemId = itemId;
                event.from = world.hero.pos;
                event.to = isOnEnemy ? world.hero.pos + right : world.hero.pos;
                world.addEvent( std::move( event ) );
            };
            scene.steps
                = { { 400, attack }, { 1200, attack }, { 2000, attack }, { 2800, [power]( World & world ) { power( world, true ); } }, { 3700, [power]( World & world ) {
                                                                                                                                            power( world, false );
                                                                                                                                        } } };
        }

        // ---------------- Deaths
        for ( const ElementName & info : elementNames ) {
            for ( int32_t number = 0; number < 2; ++number ) {
                Scene & scene = _add( Group::DEATHS, std::string( info.name ) + ( number == 0 ? "" : ", other creatures" ), "Three creatures die one by one.", 4200 );
                scene.prepare = [number]( World & world ) {
                    for ( int32_t i = 0; i < 3; ++i ) {
                        addDummy( world, getUsualKind( number * 3 + i ), { i * 2 - 2, -2 } );
                    }
                };
                for ( int32_t i = 0; i < 3; ++i ) {
                    scene.steps.push_back(
                        { 500.0 + 1000 * i, [i, element = info.element]( World & world ) { killAt( world, world.hero.pos + Pos{ i * 2 - 2, -2 }, element ); } } );
                }
            }
        }
        {
            Scene & scene = _add( Group::DEATHS, "Fall", "The blow pushes the creature into a chasm.", 2600 );
            scene.prepare = []( World & world ) {
                for ( const Pos & offset : { Pos{ 2, -1 }, Pos{ 2, 0 }, Pos{ 2, 1 }, Pos{ 3, -1 }, Pos{ 3, 0 }, Pos{ 3, 1 } } ) {
                    world.floor.at( world.hero.pos + offset ).type = TileType::CHASM;
                }
                addDummy( world, getUsualKind( 0 ), right );
            };
            scene.steps = { { 600, []( World & world ) {
                                 Actor * actor = world.getActorAt( world.hero.pos + right );
                                 if ( actor != nullptr ) {
                                     world.push( *actor, right, 1, 0 );
                                 }
                             } } };
        }

        // ---------------- Explosions
        for ( const ElementName & info : elementNames ) {
            for ( int32_t radius = 1; radius <= 2; ++radius ) {
                Scene & scene = _add( Group::EXPLOSIONS, std::string( info.name ) + ", radius " + std::to_string( radius ), "It hurts everybody around.", 2200 );
                scene.prepare = []( World & world ) {
                    addDummy( world, getUsualKind( 0 ), { 3, 0 } );
                    addDummy( world, getUsualKind( 1 ), { 4, -1 } );
                };
                scene.steps = { { 500, [radius, element = info.element]( World & world ) {
                                     world.explode( world.hero.pos + Pos{ 3, 0 }, radius, makeBlow( 3, element, {} ), false );
                                 } } };
            }
        }
        {
            Scene & scene = _add( Group::EXPLOSIONS, "Bomb and kegs", "A bomb of the hero, then a chain of kegs.", 5200 );
            scene.isClockRunning = true;
            scene.prepare = []( World & world ) {
                for ( const Pos & offset : { Pos{ 3, 0 }, Pos{ 4, 1 }, Pos{ 5, 0 } } ) {
                    Fixture fixture;
                    fixture.type = FixtureType::POWDER_KEG;
                    fixture.pos = world.hero.pos + offset;
                    world.floor.at( fixture.pos ).type = TileType::OBJECT;
                    world.floor.fixtures.push_back( fixture );
                }
            };
            scene.steps = { { 400,
                              []( World & world ) {
                                  Bomb bomb;
                                  bomb.pos = world.hero.pos + Pos{ 2, 0 };
                                  world.bombs.push_back( bomb );
                              } },
                            { 1000, []( World & world ) { world.act( { ActionType::MOVE, left, onlyWalk, true } ); } },
                            { 1300, []( World & world ) { world.act( { ActionType::MOVE, left, onlyWalk, true } ); } } };
        }

        // ---------------- Statuses
        constexpr std::array<const char *, static_cast<size_t>( Status::COUNT )> statusNames{ "Stun", "Frozen", "Burning", "Poison", "Fear", "Charm", "Mark" };
        for ( size_t i = 0; i < statusNames.size(); ++i ) {
            const Status status = static_cast<Status>( i );
            const bool isForHero = status != Status::FEAR && status != Status::CHARM;
            Scene & scene = _add( Group::STATUSES, statusNames[i], isForHero ? "Two enemies, then the hero." : "Two enemies.", 4200 );
            scene.prepare = []( World & world ) {
                addDummy( world, getUsualKind( 0 ), { 2, 0 } );
                addDummy( world, getUsualKind( 3 ), { 3, 1 } );
            };
            scene.steps = { { 400, [status]( World & world ) {
                                 for ( Actor & enemy : world.enemies ) {
                                     world.addStatus( enemy, status, 4 );
                                 }
                             } } };
            if ( isForHero ) {
                scene.steps.push_back( { 1800, [status]( World & world ) { world.addStatus( world.hero, status, 4 ); } } );
            }
        }

        // ---------------- Abilities
        for ( const HeroInfo & info : getHeroes() ) {
            for ( const bool isRight : { true, false } ) {
                Scene & scene
                    = _add( Group::ABILITIES, std::string( _( info.name ) ) + ( isRight ? ", to the right" : ", upwards" ), _( info.abilityDescription ), 2800 );
                const Pos direction = isRight ? right : Pos{ 0, -1 };
                scene.prepare = [type = info.type, direction]( World & world ) {
                    world.heroType = type;
                    world.updateStats();
                    addDummy( world, getUsualKind( 0 ), direction * 2 );
                    addDummy( world, getUsualKind( 1 ), direction * 3 );
                };
                scene.steps = { { 500, [direction]( World & world ) { world.act( { ActionType::ABILITY, direction, 0, true } ); } } };
            }
        }

        // ---------------- Creatures fight by the usual rules. The hero cannot die here.
        for ( const EnemyInfo & info : getEnemies() ) {
            Scene & scene = _add( Group::CREATURES, _( info.name ), _( info.description ), info.isBoss ? 16000 : 8000 );
            scene.isClockRunning = true;
            scene.prepare = [kind = info.kind]( World & world ) {
                world.cheats.areEnemiesFrozen = false;
                const int32_t health = getEnemy( kind ).hp;
                addDummy( world, kind, { 5, 1 }, health );
            };
            scene.steps = { { info.isBoss ? 14000.0 : 6300.0, []( World & world ) {
                                 for ( Actor & enemy : world.enemies ) {
                                     if ( enemy.isAlive() ) {
                                         world.hurt( enemy, makeBlow( 500, Element::PHYSICAL, getDirection( world.hero.pos, enemy.pos ) ) );
                                     }
                                 }
                             } } };
        }

        // ---------------- Heroes
        for ( const HeroInfo & info : getHeroes() ) {
            Scene & scene = _add( Group::HEROES, _( info.name ), "Steps, an attack, a wound, a potion and the death.", 7000 );
            scene.prepare = [type = info.type]( World & world ) {
                world.heroType = type;
                world.updateStats();
                addDummy( world, getUsualKind( 0 ), { 3, 0 } );
            };
            const auto walk = []( const Pos & direction ) { return [direction]( World & world ) { world.act( { ActionType::MOVE, direction, onlyWalk, true } ); }; };
            scene.steps = { { 400, walk( { 0, 1 } ) },
                            { 650, walk( { 0, -1 } ) },
                            { 900, walk( right ) },
                            { 1150, walk( right ) },
                            { 1700, []( World & world ) { world.act( { ActionType::MOVE, right, 0, true } ); } },
                            { 2700,
                              []( World & world ) {
                                  world.cheats.isImmortal = false;
                                  Damage damage = makeBlow( 1, Element::PHYSICAL, left );
                                  damage.sourceId = 0;
                                  world.hurt( world.hero, damage );
                              } },
                            { 3700, []( World & world ) { world.heal( world.hero, 5 ); } },
                            { 4800, []( World & world ) {
                                 world.hero.hp = 1;
                                 Damage damage = makeBlow( 500, Element::PHYSICAL, left );
                                 damage.sourceId = 0;
                                 world.hurt( world.hero, damage );
                             } } };
        }

        // ---------------- Floor
        const auto addTiles = [this]( const std::string & name, const std::string & text, std::function<void( World &, const Pos & )> change ) {
            Scene & scene = _add( Group::FLOOR, name, text, 5000 );
            scene.isClockRunning = true;
            scene.prepare = [change]( World & world ) {
                for ( int32_t y = -1; y <= 1; ++y ) {
                    for ( int32_t x = 2; x <= 4; ++x ) {
                        change( world, world.hero.pos + Pos{ x, y } );
                    }
                }
                addDummy( world, getUsualKind( 0 ), { -3, 0 } );
            };
        };
        const auto getTileChange = []( const TileType type, const uint8_t variant ) {
            return [type, variant]( World & world, const Pos & pos ) {
                world.floor.at( pos ).type = type;
                world.floor.at( pos ).variant = variant;
            };
        };
        addTiles( "Water", "Waves.", getTileChange( TileType::WATER, 0 ) );
        addTiles( "Chasm", "The edge of it.", getTileChange( TileType::CHASM, 0 ) );
        addTiles( "Moving spikes", "They hurt only when they are up.", getTileChange( TileType::SPIKES, 1 ) );
        addTiles( "Spikes", "They are always up.", getTileChange( TileType::SPIKES, 0 ) );
        addTiles( "Fire", "It burns for several turns.", []( World & world, const Pos & pos ) { world.addFire( pos, 5 ); } );
        addTiles( "Eternal fire", "It never goes out.", []( World & world, const Pos & pos ) { world.floor.at( pos ).fire = eternalFire; } );
        addTiles( "Poison", "The cloud disappears slowly.", []( World & world, const Pos & pos ) { world.addPoison( pos, 5 ); } );

        // ---------------- Other
        const auto addOther = [this]( const std::string & name, const std::string & text, const double duration, std::vector<Step> steps ) {
            Scene & scene = _add( Group::OTHER, name, text, duration );
            scene.prepare = []( World & world ) { addDummy( world, getUsualKind( 0 ), { 3, 0 } ); };
            scene.steps = std::move( steps );
        };
        addOther( "Chain lightning", "It jumps between enemies.", 2600,
                  { { 300,
                      []( World & world ) {
                          addDummy( world, getUsualKind( 1 ), { 5, 1 } );
                          addDummy( world, getUsualKind( 2 ), { 4, -2 } );
                      } },
                    { 1000, []( World & world ) { world.chainLightning( world.hero.pos, 3, makeBlow( 2, Element::LIGHTNING, right ) ); } } } );
        for ( const auto & [type, name] :
              { std::pair<Projectile, const char *>{ Projectile::ARROW, "Arrow" }, std::pair<Projectile, const char *>{ Projectile::MAGIC, "Magic" },
                std::pair<Projectile, const char *>{ Projectile::FIREBALL, "Fireball" }, std::pair<Projectile, const char *>{ Projectile::ICE, "Ice bolt" },
                std::pair<Projectile, const char *>{ Projectile::BONE, "Bone" }, std::pair<Projectile, const char *>{ Projectile::ROCK, "Rock" },
                std::pair<Projectile, const char *>{ Projectile::LIGHTNING, "Lightning bolt" } } ) {
            const int32_t value = static_cast<int32_t>( type );
            const auto shoot = [value]( World & world ) { showEvent( world, EventType::PROJECTILE, world.hero.pos + Pos{ 3, 0 }, value ); };
            addOther( std::string( "Projectile: " ) + name, "It flies twice.", 2400, { { 400, shoot }, { 1300, shoot } } );
        }
        addOther( "Teleport", "The hero appears at another place.", 2200,
                  { { 500, []( World & world ) { world.teleport( world.hero, world.hero.pos + Pos{ -3, 1 } ); } } } );
        addOther( "Torch", "It goes out and is lit again.", 4200,
                  { { 500, []( World & world ) { world.addTorch( -maxTorch ); } }, { 2400, []( World & world ) { world.addTorch( maxTorch ); } } } );
        addOther( "Doors", "Bars are closed and opened.", 3600,
                  { { 500, []( World & world ) { world.setDoors( world.floor.rooms.front(), true ); } },
                    { 2000, []( World & world ) { world.setDoors( world.floor.rooms.front(), false ); } } } );
        _scenes.back().prepare = []( World & world ) {
            const Pos door{ 1 + roomWidth, world.hero.pos.y };
            world.floor.at( door ).type = TileType::DOORWAY;
            world.floor.rooms.front().doors.push_back( door );
        };
        addOther( "Cracked wall", "A bomb breaks it.", 2600,
                  { { 700, []( World & world ) { world.explode( world.hero.pos + Pos{ 2, 0 }, 1, makeBlow( 2, Element::FIRE, {} ), false ); } } } );
        _scenes.back().prepare = []( World & world ) {
            for ( int32_t y = -1; y <= 1; ++y ) {
                world.floor.at( world.hero.pos + Pos{ 3, y } ).type = TileType::CRACKED_WALL;
            }
        };
        addOther( "Gold and an artifact", "The hero takes things from the floor.", 4200,
                  { { 700, []( World & world ) { world.act( { ActionType::MOVE, left, onlyWalk, true } ); } },
                    { 1700, []( World & world ) { world.act( { ActionType::MOVE, left, onlyWalk, true } ); } } } );
        _scenes.back().prepare = []( World & world ) {
            Pickup pickup;
            pickup.type = PickupType::GOLD;
            pickup.value = 20;
            pickup.pos = world.hero.pos + Pos{ -1, 0 };
            world.addPickup( pickup );
            pickup.type = PickupType::ARTIFACT;
            pickup.value = 0;
            pickup.itemId = 1;
            pickup.pos = world.hero.pos + Pos{ -2, 0 };
            world.addPickup( pickup );
        };
        addOther( "Room is cleared", "The last enemy is dead.", 2600, { { 500, []( World & world ) { showEvent( world, EventType::ROOM_CLEARED, world.hero.pos ); } } } );
        addOther( "Announcement", "Something important.", 3600, { { 300, []( World & world ) { world.addBanner( "Announcement", "It is a test.", false ); } } } );
        addOther( "Boss", "The boss appears.", 5000, { { 600, []( World & world ) {
                                                            Event event;
                                                            event.type = EventType::BOSS_APPEARED;
                                                            event.actorId = world.enemies.front().id;
                                                            event.monsterId = world.enemies.front().monsterId;
                                                            event.to = world.enemies.front().pos;
                                                            world.addEvent( std::move( event ) );
                                                        } } } );
        _scenes.back().prepare = []( World & world ) {
            const auto & enemies = getEnemies();
            const auto iter = std::find_if( enemies.begin(), enemies.end(), []( const EnemyInfo & info ) { return info.isBoss; } );
            if ( iter != enemies.end() ) {
                addDummy( world, iter->kind, { 3, 0 } );
            }
        };
        addOther( "Victory", "The end of the last floor.", 5000, { { 500, []( World & world ) { showEvent( world, EventType::VICTORY, world.hero.pos ); } } } );
    }
}
