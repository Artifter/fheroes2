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

#include "dungeon.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "cursor.h"
#include "dungeon_canvas.h"
#include "dungeon_dev.h"
#include "dungeon_feats.h"
#include "dungeon_menu.h"
#include "dungeon_motion.h"
#include "dungeon_records.h"
#include "dungeon_save.h"
#include "dungeon_story.h"
#include "dungeon_view.h"
#include "dungeon_world.h"
#include "image.h"
#include "localevent.h"
#include "math_base.h"
#include "rand.h"
#include "screen.h"
#include "timing.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // While a key is held the hero attacks with this rhythm. The player can press keys faster than that.
    constexpr double strikePeriod{ 260 };
    constexpr double shortestStrikePeriod{ 120 };

    // The same when enemies have their own clock: the hero must not be faster than everybody.
    constexpr double realTimeStrikePeriod{ 380 };
    constexpr double shortestRealTimeStrikePeriod{ 320 };
    constexpr double realTimeStepDuration{ 175 };

    // The player can press the key of a dash a bit too early.
    constexpr double dashPatience{ 170 };

    // Even the shortest press moves the hero.
    constexpr double shortestPress{ 45 };

    // The hero enters dangerous places only if the key is pressed when he is not further than this from the border. It is a bit more than a half of a tile.
    constexpr float shortDistance{ 27 };

    // The last moments of the hero must be visible before the results.
    constexpr double endingDuration{ 2100 };
    // The player can skip the rest of it with any key.
    constexpr double shortestEnding{ 650 };

    // The screen limits the frame rate itself in most cases. This is the limit for all others.
    constexpr double minFrameDuration{ 1000.0 / 144 };

    enum class RunResult : uint8_t
    {
        RESTART,
        // The developer panel knows which run it is.
        NEXT_TEST,
        CHOOSE_HERO,
        QUIT
    };

    Pos getWalkDirection( const fheroes2::Key key )
    {
        switch ( key ) {
        case fheroes2::Key::KEY_W:
        case fheroes2::Key::KEY_KP_8:
            return { 0, -1 };
        case fheroes2::Key::KEY_S:
        case fheroes2::Key::KEY_KP_2:
            return { 0, 1 };
        case fheroes2::Key::KEY_A:
        case fheroes2::Key::KEY_KP_4:
            return { -1, 0 };
        case fheroes2::Key::KEY_D:
        case fheroes2::Key::KEY_KP_6:
            return { 1, 0 };
        default:
            return {};
        }
    }

    Pos getStrikeDirection( const fheroes2::Key key )
    {
        switch ( key ) {
        case fheroes2::Key::KEY_UP:
            return { 0, -1 };
        case fheroes2::Key::KEY_DOWN:
            return { 0, 1 };
        case fheroes2::Key::KEY_LEFT:
            return { -1, 0 };
        case fheroes2::Key::KEY_RIGHT:
            return { 1, 0 };
        default:
            return {};
        }
    }

    std::optional<Action> getAction( const fheroes2::Key key, const Pos & facing )
    {
        switch ( key ) {
        case fheroes2::Key::KEY_SPACE:
            return Action{ ActionType::ABILITY, facing, 0 };
        case fheroes2::Key::KEY_E:
        case fheroes2::Key::KEY_KP_5:
            return Action{ ActionType::WAIT, {}, 0 };
        case fheroes2::Key::KEY_1:
            return Action{ ActionType::USE, {}, 0 };
        case fheroes2::Key::KEY_2:
            return Action{ ActionType::USE, {}, 1 };
        case fheroes2::Key::KEY_3:
            return Action{ ActionType::USE, {}, 2 };
        default:
            return {};
        }
    }

    class Run
    {
    public:
        Run( SavedRun & savedRun, DevPanel & dev )
            : _dev( dev )
            , _savedRun( savedRun )
            , _world( savedRun.getWorld() )
            , _view( _world )
            , _hud( _world )
        {
            _dev.attach( _savedRun, _view );
            _processEvents();
            // A continued run starts in the middle of a floor, so there is no event about it.
            playFloorMusic( _world );
            _startClock();
        }

        RunResult play()
        {
            LocalEvent & le = LocalEvent::Get();
            fheroes2::Time frameTimer;

            while ( true ) {
                if ( _dev.isOpen() ) {
                    const DevPanel::Result result = _showDevPanel();
                    if ( result != DevPanel::Result::CLOSED ) {
                        return result == DevPanel::Result::NEXT_RUN ? RunResult::NEXT_TEST : RunResult::QUIT;
                    }
                    frameTimer.reset();
                }

                // This call must not draw anything by itself, otherwise some frames would be shown twice and the movement would not be smooth.
                if ( !le.HandleEvents( false, true ) ) {
                    return RunResult::QUIT;
                }

                if ( _world.state != RunState::PLAYING && _endingTime > shortestEnding
                     && ( le.MouseClickLeft() || ( le.isAnyKeyPressed() && !le.isKeyPressRepeated() ) ) ) {
                    _endingTime = endingDuration;
                    continue;
                }

                // The operating system repeats key events with its own speed. They must be ignored, otherwise the hero would run too fast and without any control.
                if ( le.isAnyKeyPressed() && !le.isKeyPressRepeated() ) {
                    const fheroes2::Key key = le.getPressedKeyValue();

                    if ( key == fheroes2::Key::KEY_ESCAPE || key == fheroes2::Key::KEY_P || key == fheroes2::Key::KEY_TAB ) {
                        PauseResult result = showPause( _world );
                        while ( result == PauseResult::TOGGLE_FULL_SCREEN || result == PauseResult::TOGGLE_REAL_TIME ) {
                            // The game is visible behind the menu.
                            if ( result == PauseResult::TOGGLE_FULL_SCREEN ) {
                                toggleFullScreen();
                            }
                            else {
                                getRecords().isRealTime = !getRecords().isRealTime;
                                saveRecords();
                                _startClock();
                            }
                            _draw( 0 );
                            result = showPause( _world );
                        }

                        if ( result == PauseResult::RESTART ) {
                            return RunResult::RESTART;
                        }
                        if ( result == PauseResult::LEAVE ) {
                            return RunResult::CHOOSE_HERO;
                        }

                        _press = {};
                        _tapTime = 0;
                        _newStrike = {};
                        _queuedAction.reset();
                        frameTimer.reset();
                        continue;
                    }

                    if ( DevPanel::isOpeningKey( key ) && _world.state == RunState::PLAYING ) {
                        _dev.open();
                        continue;
                    }

                    if ( key == fheroes2::Key::KEY_F4 ) {
                        toggleFullScreen();
                        frameTimer.reset();
                        continue;
                    }

                    _pressKey( key );
                }

                if ( le.MouseClickLeft() ) {
                    _queuedAction = _getMouseAction();
                }

                // Quick clicks do not make the hero stronger.
                const bool isTooEarly = _isRealTime() && _queuedAction && _queuedAction->type == ActionType::MOVE && _strikeTime > 0;
                if ( _queuedAction && !isTooEarly && _world.state == RunState::PLAYING ) {
                    // The player is never slowed down by animations.
                    if ( _view.isBusy() ) {
                        _view.skip();
                    }

                    if ( _isRealTime() && _queuedAction->type == ActionType::MOVE ) {
                        _strikeTime = _getRealTimeStrikePeriod();
                    }
                    _act( *_queuedAction, _world.hero.pos );
                    _queuedAction.reset();
                }

                const double deltaTime = frameTimer.getS() * 1000;
                if ( deltaTime < minFrameDuration ) {
                    fheroes2::delayforMs( 1 );
                    continue;
                }
                frameTimer.reset();

                // A hidden or a frozen window must not make everything jump.
                const double time = std::min( deltaTime, 100.0 ) * _dev.getSpeed();

                _updateHero( time );
                _updateStrikes();
                if ( !le.isWindowInactive() ) {
                    _updateClock( time );
                }
                _draw( time );

                if ( _world.state != RunState::PLAYING ) {
                    _endingTime += time;
                    if ( _endingTime > endingDuration ) {
                        if ( _world.state == RunState::VICTORY && !showEnding( _world ) ) {
                            return RunResult::QUIT;
                        }
                        const bool isRestart = showResults( _world, _report, _unlocked );
                        if ( !showDiscoveries( _world ) ) {
                            return RunResult::QUIT;
                        }
                        return isRestart ? RunResult::RESTART : RunResult::CHOOSE_HERO;
                    }
                }
            }
        }

    private:
        DevPanel & _dev;
        SavedRun & _savedRun;
        World & _world;
        View _view;
        Hud _hud;

        RunReport _report;
        // Goals that were reached during this run.
        std::vector<const FeatInfo *> _unlocked;

        std::optional<Action> _queuedAction;
        double _endingTime{ 0 };

        HeroMotion _motion;
        // The hero is moved by the player, otherwise he is moved by events.
        bool _isFree{ false };
        // All tiles near the hero, he is in the middle.
        static constexpr int32_t barrierDistance{ 2 };
        std::array<HeroMotion::Barrier, 25> _barriers{};

        // The direction where the hero looks. The world learns it only when there is an action.
        Pos _facing;
        // The last pressed key which has not done anything yet, and the tile where the hero was at this moment. It opens doors and allows to go to dangerous places.
        // Keys that have been held before do not.
        Pos _press;
        Pos _pressTile;
        bool _isPressedNear{ false };
        // Short presses must not be lost.
        Pos _tap;
        double _tapTime{ 0 };
        // The hero does not walk until keys are released or pressed again.
        bool _isWaitingForKey{ false };

        Pos _newStrike;
        // Time until the next attack.
        double _strikeTime{ 0 };

        // The key of a dash was pressed not longer ago than this.
        double _dashTime{ 0 };

        // Time since the last tick of the clock.
        double _clockTime{ 0 };

        // The hero can get into the given tile, but if he gets into any other one then somebody else has moved him.
        void _act( const Action & action, const Pos target )
        {
            const Pos from = _world.hero.pos;
            Action currentAction = action;
            currentAction.isFree = _isRealTime() && action.type != ActionType::CLOCK;
            _savedRun.act( currentAction );

            if ( _isFree && _world.hero.pos != from && _world.hero.pos != target ) {
                _isFree = false;
                _view.stopHeroMotion();
            }

            if ( _world.state != RunState::PLAYING && !_savedRun.isTest() ) {
                _report = registerRun( _savedRun.getSetup(), _world );
            }

            _processEvents();

            if ( _savedRun.isTest() ) {
                return;
            }

            for ( const FeatInfo * feat : checkFeats( _world, _savedRun.getTracker() ) ) {
                _hud.announce( *feat );
                _unlocked.push_back( feat );
            }
        }

        void _processEvents()
        {
            std::vector<Event> events = _savedRun.takeEvents();

            const auto newFloor = std::find_if( events.begin(), events.end(), []( const Event & event ) { return event.type == EventType::NEW_FLOOR; } );
            if ( newFloor != events.end() ) {
                // Whatever happened before is not visible anymore.
                events.erase( events.begin(), newFloor );

                _view.onNewFloor();
                _hud.onNewFloor();
                playFloorMusic( _world );

                _isFree = false;
                _press = {};
                _tapTime = 0;
                // The player must look around first.
                _isWaitingForKey = true;
                _startClock();
            }

            _view.addEvents( events );
            _hud.addEvents( events );
        }

        // The game stands still while the developer panel is open.
        DevPanel::Result _showDevPanel()
        {
            if ( _isFree ) {
                _isFree = false;
                _view.stopHeroMotion();
            }

            DevPanel::Result result = _dev.update();
            while ( result == DevPanel::Result::OPEN ) {
                if ( _dev.isWorldChanged() ) {
                    _processEvents();
                }
                if ( _dev.getClockTime() > 0 ) {
                    _updateClock( _dev.getClockTime() );
                }
                if ( !_dev.drawStage() ) {
                    _draw( _dev.getPictureTime() );
                }
                result = _dev.update();
            }

            if ( _dev.isWorldChanged() ) {
                _processEvents();
            }
            _press = {};
            _tapTime = 0;
            _newStrike = {};
            _queuedAction.reset();
            _startClock();
            return result;
        }

        static bool _isRealTime()
        {
            return getRecords().isRealTime;
        }

        // In which part of his tile the hero stands, see ActionType::CLOCK. Shots do not care about tiles.
        Pos _getHeroShift() const
        {
            const fheroes2::PointBase2D<float> place = _view.getHeroPlace();
            const auto getPart = []( const float value, const int32_t tile ) {
                const float part = value / HeroMotion::tileSize - static_cast<float>( tile ) - 0.5F;
                return part < -1.0F / 6 ? -1 : ( part > 1.0F / 6 ? 1 : 0 );
            };
            return { getPart( place.x, _world.hero.pos.x ), getPart( place.y, _world.hero.pos.y ) };
        }

        double _getRealTimeStrikePeriod() const
        {
            return realTimeStrikePeriod * 100 / std::max( _world.stats.attackSpeed, 50 );
        }

        double _getTurnDuration() const
        {
            return _dev.getTurnDuration() > 0 ? _dev.getTurnDuration() : _world.getTurnDuration();
        }

        void _startClock()
        {
            _clockTime = -900;
            _view.setTurnDuration( _isRealTime() ? _getTurnDuration() : 0.0 );
        }

        void _updateStrikes()
        {
            for ( const ShotHit & hit : _view.takeStrikes() ) {
                const Actor * enemy = _world.getActorById( hit.actorId );
                if ( enemy != nullptr && enemy->isAlive() && _world.state == RunState::PLAYING ) {
                    _act( { ActionType::STRIKE, hit.direction, 0, true, enemy->pos - _world.hero.pos }, _world.hero.pos );
                }
            }
        }

        void _updateClock( const double time )
        {
            if ( !_isRealTime() ) {
                return;
            }

            _clockTime += time;
            // Artifacts can change it at any moment.
            _view.setTurnDuration( _getTurnDuration() );

            const double period = _getTurnDuration() / clockGroupCount;
            while ( _clockTime >= period && _world.state == RunState::PLAYING ) {
                _clockTime -= period;

                _act( { ActionType::CLOCK, _getHeroShift(), 0 }, _world.hero.pos );
            }
            _view.setClockTime( _clockTime );
        }

        bool _isEnemyNear()
        {
            const std::vector<Actor *> enemies = _world.getVisibleEnemies();
            return std::any_of( enemies.begin(), enemies.end(), []( const Actor * enemy ) { return enemy->isAwake; } );
        }

        void _pressKey( const fheroes2::Key key )
        {
            const Pos walk = getWalkDirection( key );
            if ( walk != Pos{} ) {
                _press = walk;
                _pressTile = _world.hero.pos;

                const fheroes2::PointBase2D<float> place = _view.getHeroPlace();
                const float shift = walk.x != 0 ? ( place.x / HeroMotion::tileSize - static_cast<float>( _pressTile.x ) ) * static_cast<float>( walk.x )
                                                : ( place.y / HeroMotion::tileSize - static_cast<float>( _pressTile.y ) ) * static_cast<float>( walk.y );
                const float border = walk.x + walk.y > 0 ? 1.0F : 0.0F;
                _isPressedNear = ( border - shift ) * HeroMotion::tileSize <= shortDistance;

                _tap = walk;
                _tapTime = shortestPress;
                _isWaitingForKey = false;
                return;
            }

            const Pos strike = getStrikeDirection( key );
            if ( strike != Pos{} ) {
                _newStrike = strike;
                return;
            }

            if ( key == fheroes2::Key::KEY_LEFT_SHIFT || key == fheroes2::Key::KEY_RIGHT_SHIFT ) {
                _dashTime = dashPatience;
                return;
            }

            // Only one key press is remembered while the previous turn is shown, otherwise the hero would continue to act on his own.
            const std::optional<Action> action = getAction( key, _facing == Pos{} ? _world.hero.facing : _facing );
            if ( action ) {
                _queuedAction = action;
            }
        }

        // The last pressed key is more important if directions are opposite.
        Pos _getWalk() const
        {
            Pos result;
            const auto add = [&result]( const Pos & direction ) {
                result.x = direction.x != 0 ? direction.x : result.x;
                result.y = direction.y != 0 ? direction.y : result.y;
            };

            for ( const fheroes2::Key key : LocalEvent::Get().getHeldKeys() ) {
                add( getWalkDirection( key ) );
            }
            if ( _tapTime > 0 ) {
                add( _tap );
            }
            return result;
        }

        static Pos _getHeldStrike()
        {
            Pos result;
            for ( const fheroes2::Key key : LocalEvent::Get().getHeldKeys() ) {
                const Pos direction = getStrikeDirection( key );
                result = direction != Pos{} ? direction : result;
            }
            return result;
        }

        // Places that hurt or cost something. The hero does not go there just because the player is still holding a key.
        // Spikes and fire do not stop the hero: it is the player who must watch his step.
        bool _isDangerous( const Pos & tile ) const
        {
            const Cell & cell = _world.floor.at( tile );
            if ( cell.type == TileType::CHASM ) {
                return true;
            }

            return std::any_of( _world.floor.pickups.begin(), _world.floor.pickups.end(), [&tile]( const Pickup & pickup ) {
                return pickup.pos == tile
                       && ( pickup.goldPrice > 0 || pickup.healthPrice > 0 || pickup.group != 0 || ( pickup.type == PickupType::CHEST && pickup.value == 2 ) );
            } );
        }

        void _updateBarriers()
        {
            const Pos & center = _world.hero.pos;
            const std::vector<Actor *> enemies = _world.getVisibleEnemies();
            const auto isUnderAttack = [&enemies]( const Pos & tile ) {
                return std::any_of( enemies.begin(), enemies.end(), [&tile]( const Actor * enemy ) {
                    return enemy->intent.type == IntentType::ATTACK
                           && std::find( enemy->intent.tiles.begin(), enemy->intent.tiles.end(), tile ) != enemy->intent.tiles.end();
                } );
            };
            // Nothing must hold the hero who is already running away.
            const bool isAttackImportant = !_isRealTime() && !isUnderAttack( center );

            size_t index = 0;
            for ( int32_t y = -barrierDistance; y <= barrierDistance; ++y ) {
                for ( int32_t x = -barrierDistance; x <= barrierDistance; ++x ) {
                    HeroMotion::Barrier & barrier = _barriers[index];
                    ++index;

                    const Pos tile = center + Pos{ x, y };
                    barrier = HeroMotion::Barrier::NONE;
                    if ( tile == center ) {
                        continue;
                    }

                    const Actor * actor = _world.getActorAt( tile );
                    if ( actor != nullptr && World::isHostile( *actor ) ) {
                        barrier = HeroMotion::Barrier::CREATURE;
                    }
                    else if ( _world.floor.at( tile ).type != TileType::CHASM && !_world.isPassable( tile, _world.hero ) ) {
                        barrier = HeroMotion::Barrier::WALL;
                    }
                    else if ( _isDangerous( tile ) || ( isAttackImportant && isUnderAttack( tile ) ) ) {
                        const bool isAllowed = _isPressedNear && _press != Pos{} && center == _pressTile && tile == center + _press;
                        barrier = isAllowed ? HeroMotion::Barrier::NONE : HeroMotion::Barrier::LINE;
                    }
                }
            }
        }

        HeroMotion::Barrier _getBarrier( const Pos & center, const Pos & tile ) const
        {
            const int32_t x = tile.x - center.x + barrierDistance;
            const int32_t y = tile.y - center.y + barrierDistance;
            constexpr int32_t size{ barrierDistance * 2 + 1 };
            return x < 0 || y < 0 || x >= size || y >= size ? HeroMotion::Barrier::WALL : _barriers[static_cast<size_t>( y * size + x )];
        }

        // Shots and long weapons reach enemies that are far away.
        void _strike( const Pos & direction )
        {
            _strikeTime = _isRealTime() ? _getRealTimeStrikePeriod() : strikePeriod;
            _facing = direction;

            if ( _isRealTime() ) {
                // The world learns about it when the weapon or the shot reaches somebody.
                _view.strike( direction, false );
                return;
            }

            const int32_t reach = std::max( { 1, _world.stats.reach, _world.stats.shootingRange } );
            const Actor * enemy = _world.findTarget( _world.hero.pos, direction, reach, true );
            if ( enemy != nullptr && ( enemy->pos == _world.hero.pos + direction || _world.floor.at( enemy->pos ).isVisible ) ) {
                _act( { ActionType::MOVE, direction, 0 }, _world.hero.pos );
            }
            else {
                // It is not a turn, so nothing happens to the hero while he is waving his weapon.
                _view.strike( direction, true );
            }
        }

        // The hero is standing next to something and the player is still pressing the key.
        void _push( const Pos & direction )
        {
            const Pos tile = _world.hero.pos + direction;
            const Actor * actor = _world.getActorAt( tile );
            if ( actor != nullptr && World::isHostile( *actor ) ) {
                if ( _strikeTime <= 0 ) {
                    _strike( direction );
                }
                return;
            }

            // Doors, altars, torches and everything else that needs a new press.
            if ( direction != _press || _pressTile != _world.hero.pos || _getBarrier( _world.hero.pos, tile ) != HeroMotion::Barrier::WALL ) {
                return;
            }
            _press = {};
            _act( { ActionType::MOVE, direction, onlyWalk }, _world.hero.pos );
        }

        // The player can press keys faster than the hero attacks while a key is held.
        static double _getEarlyStrikeTime()
        {
            return _isRealTime() ? realTimeStrikePeriod - shortestRealTimeStrikePeriod : strikePeriod - shortestStrikePeriod;
        }

        void _updateHero( const double time )
        {
            Pos walk = _getWalk();
            _tapTime = std::max( _tapTime - time, 0.0 );
            _strikeTime = std::max( _strikeTime - time, 0.0 );
            _dashTime = std::max( _dashTime - time, 0.0 );

            if ( _world.state != RunState::PLAYING ) {
                if ( _isFree ) {
                    _view.setHeroMotion( _motion.getX(), _motion.getY(), 0, 0 );
                }
                return;
            }

            if ( _isWaitingForKey ) {
                _isWaitingForKey = walk != Pos{};
                walk = {};
            }

            if ( _dashTime > 0 && _isRealTime() && _world.dashCooldown == 0 && !_world.hero.has( Status::STUN ) && !_world.hero.has( Status::FROZEN )
                 && !_view.isHeroMoving() ) {
                const Pos direction = walk != Pos{} ? walk : ( _facing != Pos{} ? _facing : _world.hero.facing );
                _dashTime = 0;
                _act( { ActionType::DASH, direction, 0 }, _world.hero.pos );
                if ( _world.state != RunState::PLAYING ) {
                    return;
                }
            }

            const bool isNewStrike = _newStrike != Pos{};
            const Pos strike = isNewStrike ? _newStrike : _getHeldStrike();

            if ( _world.hero.has( Status::STUN ) || _world.hero.has( Status::FROZEN ) ) {
                // He tries to do something but the turn is lost.
                const Pos direction = strike != Pos{} ? strike : ( walk.x != 0 ? Pos{ walk.x, 0 } : walk );
                _newStrike = {};
                if ( direction != Pos{} && _strikeTime <= 0 && !_isRealTime() ) {
                    _strikeTime = strikePeriod;
                    _act( { ActionType::MOVE, direction, onlyWalk }, _world.hero.pos );
                }
                walk = {};
            }
            else if ( strike != Pos{} && _strikeTime <= ( isNewStrike ? _getEarlyStrikeTime() : 0.0 ) ) {
                _newStrike = {};
                _strike( strike );
            }

            _walk( time, walk );
        }

        void _walk( const double time, const Pos & direction )
        {
            if ( _world.state != RunState::PLAYING ) {
                return;
            }

            if ( _view.isHeroMoving() ) {
                // He jumps or somebody pushes him.
                if ( _isFree ) {
                    _isFree = false;
                    _view.stopHeroMotion();
                }
                return;
            }

            if ( !_isFree ) {
                if ( direction == Pos{} ) {
                    return;
                }
                const fheroes2::PointBase2D<float> place = _view.getHeroPlace();
                _motion.reset( _world.hero.pos, place.x, place.y );
                _isFree = true;
            }

            const bool isEnemyNear = _isEnemyNear();
            _motion.setInput( direction );
            double duration = isEnemyNear ? carefulStepDuration : stepDuration;
            if ( _isRealTime() ) {
                // There are no free steps without turns, so the hero runs instead.
                duration = realTimeStepDuration * 100 / std::max( _world.stats.walkSpeed, 50 );
            }
            _motion.setTopSpeed( HeroMotion::tileSize / static_cast<float>( duration ) );
            _motion.setCareful( isEnemyNear );

            double timeLeft = time;
            while ( true ) {
                _updateBarriers();
                timeLeft = _motion.update( timeLeft, [this, center = _world.hero.pos]( const Pos & tile ) { return _getBarrier( center, tile ); } );

                const std::optional<Pos> crossing = _motion.getCrossing();
                if ( !crossing ) {
                    break;
                }

                const Pos target = _motion.getTile() + *crossing;
                _press = {};
                _facing = *crossing;
                _act( { ActionType::MOVE, *crossing, onlyWalk }, target );
                if ( !_isFree ) {
                    return;
                }

                if ( _world.hero.pos == target ) {
                    _motion.accept();
                }
                else {
                    _motion.refuse();
                }
                if ( _world.state != RunState::PLAYING || _world.hero.has( Status::STUN ) || _world.hero.has( Status::FROZEN ) ) {
                    _motion.setInput( {} );
                    break;
                }
            }

            const Pos touch = _motion.getTouch();
            if ( touch.x != 0 ) {
                _push( { touch.x, 0 } );
            }
            if ( touch.y != 0 && _world.state == RunState::PLAYING && _isFree ) {
                _push( { 0, touch.y } );
            }

            if ( _isFree ) {
                _view.setHeroMotion( _motion.getX(), _motion.getY(), _motion.getSpeedX(), _motion.getSpeedY() );
            }
        }

        // One step or one attack in the direction of the cursor.
        Action _getMouseAction() const
        {
            const Pos tile = _view.getTileAt( LocalEvent::Get().getMouseCursorPos() );
            if ( tile == _world.hero.pos ) {
                return { ActionType::WAIT, {}, 0 };
            }

            return { ActionType::MOVE, getDirection( _world.hero.pos, tile ), 0 };
        }

        void _draw( const double deltaTime )
        {
            _dev.startFrame();
            _view.draw( getFrame(), getCanvasScale(), deltaTime );
            _hud.drawArt( getFrame(), getCanvasScale() );

            grabScreen();
            _hud.draw( getCanvas(), deltaTime, _view.getTileAt( LocalEvent::Get().getMouseCursorPos() ) );
            _dev.draw( getCanvas() );
            mergeCanvas();
        }
    };

    RunSetup getNewSetup( const HeroType heroType )
    {
        RunSetup setup;
        setup.heroType = heroType;
        setup.seed = Rand::CurrentThreadRandomDevice()();
        setup.lockedItems = getLockedItems();

        return setup;
    }

    // Even a run without an end can have a good result.
    void giveUp( const std::unique_ptr<SavedRun> & savedRun )
    {
        if ( savedRun && !savedRun->isTest() && savedRun->getWorld().state == RunState::PLAYING && savedRun->getWorld().run.turns > 0 ) {
            registerRun( savedRun->getSetup(), savedRun->getWorld() );
        }
    }
}

void Dungeon::play()
{
    Cursor::Get().SetThemes( Cursor::POINTER );

    SavedRun::LoadResult loadResult = SavedRun::LoadResult::NOTHING;
    std::unique_ptr<SavedRun> savedRun = SavedRun::load( loadResult, getSaveFilePath() );
    DevPanel dev;

    std::string notice;
    if ( loadResult == SavedRun::LoadResult::UNUSABLE ) {
        notice = _( "The saved run belongs to another version of the game." );
    }

    if ( !showOpening() ) {
        return;
    }

    while ( true ) {
        const RunSetup dailySetup = getDailySetup();
        const StartChoice choice = showHeroSelection( savedRun.get(), dailySetup, notice );
        notice.clear();

        if ( choice.type == StartType::QUIT ) {
            return;
        }

        if ( choice.type == StartType::TEST_RUN ) {
            // The run of the player stays in its file.
            savedRun = std::make_unique<SavedRun>( getNewSetup( choice.heroType ), std::string() );
            dev.open();
        }
        else if ( choice.type != StartType::CONTINUE ) {
            giveUp( savedRun );
            savedRun = std::make_unique<SavedRun>( choice.type == StartType::DAILY_RUN ? dailySetup : getNewSetup( choice.heroType ), getSaveFilePath() );
        }

        RunResult result = Run( *savedRun, dev ).play();
        while ( result == RunResult::RESTART || result == RunResult::NEXT_TEST ) {
            if ( result == RunResult::RESTART ) {
                giveUp( savedRun );
            }
            // The daily run is always the same.
            const RunSetup setup = savedRun->getSetup();
            const bool isTest = savedRun->isTest() || result == RunResult::NEXT_TEST;
            const RunSetup nextSetup = setup.date != 0 ? setup : getNewSetup( setup.heroType );
            savedRun = std::make_unique<SavedRun>( dev.takeNextRun().value_or( nextSetup ), isTest ? std::string() : getSaveFilePath() );
            result = Run( *savedRun, dev ).play();
        }

        if ( result == RunResult::QUIT ) {
            return;
        }

        if ( savedRun->isTest() ) {
            // The run which the player had before the test.
            savedRun = SavedRun::load( loadResult, getSaveFilePath() );
        }
        else if ( savedRun->getWorld().state != RunState::PLAYING ) {
            savedRun.reset();
        }
    }
}
