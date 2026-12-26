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
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "cursor.h"
#include "dungeon_canvas.h"
#include "dungeon_feats.h"
#include "dungeon_menu.h"
#include "dungeon_records.h"
#include "dungeon_save.h"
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

    // The key which is being held repeats the step after this time. A short press must always make only one step.
    constexpr double firstRepeatDelay{ 180 };
    // The next steps follow without a pause, see stepDuration.

    // The same when enemies are near: the player needs time to see what they are going to do.
    constexpr double firstCarefulRepeatDelay{ 330 };
    constexpr double carefulStepDuration{ 270 };

    // The last moments of the hero must be visible before the results.
    constexpr double endingDuration{ 1700 };

    // The screen limits the frame rate itself in most cases. This is the limit for all others.
    constexpr double minFrameDuration{ 1000.0 / 144 };

    enum class RunResult : uint8_t
    {
        RESTART,
        CHOOSE_HERO,
        QUIT
    };

    std::optional<Action> getAction( const fheroes2::Key key, const Pos & facing )
    {
        switch ( key ) {
        case fheroes2::Key::KEY_W:
        case fheroes2::Key::KEY_UP:
        case fheroes2::Key::KEY_KP_8:
            return Action{ ActionType::MOVE, { 0, -1 }, 0 };
        case fheroes2::Key::KEY_S:
        case fheroes2::Key::KEY_DOWN:
        case fheroes2::Key::KEY_KP_2:
            return Action{ ActionType::MOVE, { 0, 1 }, 0 };
        case fheroes2::Key::KEY_A:
        case fheroes2::Key::KEY_LEFT:
        case fheroes2::Key::KEY_KP_4:
            return Action{ ActionType::MOVE, { -1, 0 }, 0 };
        case fheroes2::Key::KEY_D:
        case fheroes2::Key::KEY_RIGHT:
        case fheroes2::Key::KEY_KP_6:
            return Action{ ActionType::MOVE, { 1, 0 }, 0 };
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
        explicit Run( SavedRun & savedRun )
            : _savedRun( savedRun )
            , _world( savedRun.getWorld() )
            , _view( _world )
            , _hud( _world )
        {
            _processEvents();
            // A continued run starts in the middle of a floor, so there is no event about it.
            playFloorMusic( _world );
        }

        RunResult play()
        {
            LocalEvent & le = LocalEvent::Get();
            fheroes2::Time frameTimer;

            while ( true ) {
                // This call must not draw anything by itself, otherwise some frames would be shown twice and the movement would not be smooth.
                if ( !le.HandleEvents( false, true ) ) {
                    return RunResult::QUIT;
                }

                // The operating system repeats key events with its own speed. They must be ignored, otherwise the hero would run too fast and without any control.
                if ( le.isAnyKeyPressed() && !le.isKeyPressRepeated() ) {
                    const fheroes2::Key key = le.getPressedKeyValue();

                    if ( key == fheroes2::Key::KEY_ESCAPE || key == fheroes2::Key::KEY_P || key == fheroes2::Key::KEY_TAB ) {
                        PauseResult result = showPause( _world );
                        while ( result == PauseResult::TOGGLE_FULL_SCREEN ) {
                            // The game is visible behind the menu.
                            toggleFullScreen();
                            _draw( 0 );
                            result = showPause( _world );
                        }

                        if ( result == PauseResult::RESTART ) {
                            return RunResult::RESTART;
                        }
                        if ( result == PauseResult::LEAVE ) {
                            return RunResult::CHOOSE_HERO;
                        }

                        _heldKey = fheroes2::Key::NONE;
                        _queuedAction.reset();
                        frameTimer.reset();
                        continue;
                    }

                    if ( key == fheroes2::Key::KEY_F4 ) {
                        toggleFullScreen();
                        frameTimer.reset();
                        continue;
                    }

                    // Only one key press is remembered while the previous turn is shown, otherwise the hero would continue to move on his own.
                    _queuedAction = getAction( key, _world.hero.facing );
                    if ( _queuedAction && _queuedAction->type == ActionType::MOVE ) {
                        _heldKey = key;
                    }
                    _repeatTime = _isEnemyNear() ? firstCarefulRepeatDelay : firstRepeatDelay;
                }

                _updateHeldKey();

                if ( le.MouseClickLeft() ) {
                    _queuedAction = _getMouseAction();
                }

                if ( _queuedAction && _world.state == RunState::PLAYING ) {
                    // The player is never slowed down by animations.
                    if ( _view.isBusy() ) {
                        _view.skip();
                    }

                    _act( *_queuedAction );
                    _queuedAction.reset();
                }

                const double deltaTime = frameTimer.getS() * 1000;
                if ( deltaTime < minFrameDuration ) {
                    fheroes2::delayforMs( 1 );
                    continue;
                }
                frameTimer.reset();

                // A hidden or a frozen window must not make everything jump.
                const double time = std::min( deltaTime, 100.0 );

                _repeatStep( time );
                _view.setNextStepTime( _canRepeatStep() && !_isEnemyNear() ? std::max( _repeatTime, 0.0 ) : -1.0 );
                _draw( time );

                if ( _world.state != RunState::PLAYING ) {
                    _endingTime += time;
                    if ( _endingTime > endingDuration ) {
                        return showResults( _world, _report, _unlocked ) ? RunResult::RESTART : RunResult::CHOOSE_HERO;
                    }
                }
            }
        }

    private:
        SavedRun & _savedRun;
        World & _world;
        View _view;
        Hud _hud;

        RunReport _report;
        // Goals that were reached during this run.
        std::vector<const FeatInfo *> _unlocked;

        std::optional<Action> _queuedAction;
        fheroes2::Key _heldKey{ fheroes2::Key::NONE };
        double _repeatTime{ 0 };
        double _endingTime{ 0 };

        void _act( const Action & action )
        {
            _savedRun.act( action );
            if ( _world.state != RunState::PLAYING ) {
                _report = registerRun( _savedRun.getSetup(), _world );
            }

            _processEvents();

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

                // The player must look around first.
                _heldKey = fheroes2::Key::NONE;
            }

            _view.addEvents( events );
            _hud.addEvents( events );
        }

        bool _isEnemyNear()
        {
            const std::vector<Actor *> enemies = _world.getVisibleEnemies();
            return std::any_of( enemies.begin(), enemies.end(), []( const Actor * enemy ) { return enemy->isAwake; } );
        }

        void _updateHeldKey()
        {
            if ( _heldKey == fheroes2::Key::NONE ) {
                // Something interrupted the hero, so he waits until a key is pressed again.
                return;
            }

            const std::vector<fheroes2::Key> & keys = LocalEvent::Get().getHeldKeys();
            if ( std::find( keys.begin(), keys.end(), _heldKey ) != keys.end() ) {
                return;
            }

            // The key was released, but another direction could still be held.
            const auto key = std::find_if( keys.rbegin(), keys.rend(), [this]( const fheroes2::Key heldKey ) {
                const std::optional<Action> action = getAction( heldKey, _world.hero.facing );
                return action && action->type == ActionType::MOVE;
            } );

            _heldKey = ( key != keys.rend() ) ? *key : fheroes2::Key::NONE;
        }

        // The hero keeps walking while the key is being held, but only when it is safe and has no price. Everything else, for example an attack, needs a separate
        // key press.
        bool _canRepeatStep()
        {
            if ( _heldKey == fheroes2::Key::NONE || _world.state != RunState::PLAYING ) {
                return false;
            }

            const std::optional<Action> action = getAction( _heldKey, _world.hero.facing );
            if ( !action || action->type != ActionType::MOVE ) {
                return false;
            }

            const Pos target = _world.hero.pos + action->direction;
            const Cell & cell = _world.floor.at( target );
            if ( _world.isOpaque( target ) || cell.type == TileType::CHASM || cell.type == TileType::SPIKES || cell.type == TileType::CLOSED_BARS
                 || cell.type == TileType::LOCKED_DOOR || cell.type == TileType::OBJECT || cell.fire > 0 || _world.getActorAt( target ) != nullptr ) {
                return false;
            }

            // Long weapons and shots reach enemies that are far away.
            const int32_t reach = std::max( { 1, _world.stats.reach, _world.stats.shootingRange } );
            if ( _world.findTarget( _world.hero.pos, action->direction, reach, true ) != nullptr ) {
                return false;
            }

            const std::vector<Actor *> enemies = _world.getVisibleEnemies();
            if ( std::any_of( enemies.begin(), enemies.end(), [&target]( const Actor * enemy ) {
                     return enemy->intent.type == IntentType::ATTACK
                            && std::find( enemy->intent.tiles.begin(), enemy->intent.tiles.end(), target ) != enemy->intent.tiles.end();
                 } ) ) {
                return false;
            }

            return std::none_of( _world.floor.pickups.begin(), _world.floor.pickups.end(), [&target]( const Pickup & pickup ) {
                return pickup.pos == target
                       && ( pickup.goldPrice > 0 || pickup.healthPrice > 0 || pickup.group != 0 || ( pickup.type == PickupType::CHEST && pickup.value == 2 ) );
            } );
        }

        void _repeatStep( const double deltaTime )
        {
            // The step begins during the next frame. It must be known already now, otherwise the hero would slow down for a moment.
            _repeatTime -= deltaTime;
            if ( _repeatTime >= deltaTime ) {
                return;
            }

            if ( !_canRepeatStep() ) {
                // Otherwise the hero would make several steps at once later.
                _repeatTime = 0;
                return;
            }

            const bool isEnemyNear = _isEnemyNear();

            // The remainder is kept, otherwise every step would be late by a part of a frame.
            _repeatTime = std::max( _repeatTime + ( isEnemyNear ? carefulStepDuration : stepDuration ), 0.0 );

            const std::optional<Action> action = getAction( _heldKey, _world.hero.facing );
            const int32_t hp = _world.hero.hp;
            _act( *action );

            // The hero stops if he is hurt or meets somebody.
            if ( _world.hero.hp < hp || ( !isEnemyNear && _isEnemyNear() ) ) {
                _heldKey = fheroes2::Key::NONE;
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
            _view.draw( fheroes2::Display::instance(), getCanvasScale(), deltaTime );

            grabScreen();
            _hud.draw( getCanvas(), deltaTime, _view.getTileAt( LocalEvent::Get().getMouseCursorPos() ) );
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
        if ( savedRun && savedRun->getWorld().state == RunState::PLAYING && savedRun->getWorld().run.turns > 0 ) {
            registerRun( savedRun->getSetup(), savedRun->getWorld() );
        }
    }
}

void Dungeon::play()
{
    Cursor::Get().SetThemes( Cursor::POINTER );

    SavedRun::LoadResult loadResult = SavedRun::LoadResult::NOTHING;
    std::unique_ptr<SavedRun> savedRun = SavedRun::load( loadResult );

    std::string notice;
    if ( loadResult == SavedRun::LoadResult::UNUSABLE ) {
        notice = _( "The saved run belongs to another version of the game." );
    }

    while ( true ) {
        const RunSetup dailySetup = getDailySetup();
        const StartChoice choice = showHeroSelection( savedRun.get(), dailySetup, notice );
        notice.clear();

        if ( choice.type == StartType::QUIT ) {
            return;
        }

        if ( choice.type != StartType::CONTINUE ) {
            giveUp( savedRun );
            savedRun = std::make_unique<SavedRun>( choice.type == StartType::DAILY_RUN ? dailySetup : getNewSetup( choice.heroType ) );
        }

        RunResult result = Run( *savedRun ).play();
        while ( result == RunResult::RESTART ) {
            giveUp( savedRun );
            // The daily run is always the same.
            const RunSetup setup = savedRun->getSetup();
            savedRun = std::make_unique<SavedRun>( setup.date != 0 ? setup : getNewSetup( setup.heroType ) );
            result = Run( *savedRun ).play();
        }

        if ( result == RunResult::QUIT ) {
            return;
        }

        if ( savedRun->getWorld().state != RunState::PLAYING ) {
            savedRun.reset();
        }
    }
}
