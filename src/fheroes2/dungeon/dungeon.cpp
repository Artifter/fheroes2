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
#include <optional>
#include <string>
#include <vector>

#include "cursor.h"
#include "dungeon_canvas.h"
#include "dungeon_menu.h"
#include "dungeon_view.h"
#include "dungeon_world.h"
#include "image.h"
#include "localevent.h"
#include "math_base.h"
#include "rand.h"
#include "screen.h"
#include "settings.h"
#include "timing.h"

namespace
{
    using namespace Dungeon;

    // The key which is being held repeats the step after this time.
    constexpr double firstRepeatDelay{ 150 };
    // The next steps follow without a pause, see stepDuration.

    // The last moments of the hero must be visible before the results.
    constexpr double endingDuration{ 1700 };

    // The screen limits the frame rate itself in most cases. This is the limit for all others.
    constexpr double minFrameDuration{ 1000.0 / 144 };

    enum class RunResult : uint8_t
    {
        RESTART,
        CHOOSE_HERO,
        LEAVE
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
        explicit Run( const HeroType heroType )
            : _world( heroType, Rand::CurrentThreadRandomDevice()() )
            , _view( _world )
            , _hud( _world )
        {
            _processEvents();
        }

        RunResult play()
        {
            LocalEvent & le = LocalEvent::Get();
            fheroes2::Time frameTimer;

            while ( true ) {
                // This call must not draw anything by itself, otherwise some frames would be shown twice and the movement would not be smooth.
                if ( !le.HandleEvents( false, true ) ) {
                    return RunResult::LEAVE;
                }

                if ( le.isAnyKeyPressed() ) {
                    const fheroes2::Key key = le.getPressedKeyValue();

                    if ( key == fheroes2::Key::KEY_ESCAPE || key == fheroes2::Key::KEY_P || key == fheroes2::Key::KEY_TAB ) {
                        switch ( showPause( _world ) ) {
                        case PauseResult::RESTART:
                            return RunResult::RESTART;
                        case PauseResult::LEAVE:
                            return RunResult::LEAVE;
                        default:
                            break;
                        }

                        _heldKey = fheroes2::Key::NONE;
                        _queuedAction.reset();
                        frameTimer.reset();
                        continue;
                    }

                    // Only one key press is remembered while the previous turn is shown, otherwise the hero would continue to move on his own.
                    _queuedAction = getAction( key, _world.hero.facing );
                    _heldKey = key;
                    _repeatTime = firstRepeatDelay;
                }
                else if ( !le.isKeyBeingHold() ) {
                    _heldKey = fheroes2::Key::NONE;
                }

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
                _draw( time );

                if ( _world.state != RunState::PLAYING ) {
                    _endingTime += time;
                    if ( _endingTime > endingDuration ) {
                        return showResults( _world ) ? RunResult::RESTART : RunResult::CHOOSE_HERO;
                    }
                }
            }
        }

    private:
        World _world;
        View _view;
        Hud _hud;

        std::optional<Action> _queuedAction;
        fheroes2::Key _heldKey{ fheroes2::Key::NONE };
        double _repeatTime{ 0 };
        double _endingTime{ 0 };

        void _act( const Action & action )
        {
            _world.act( action );
            _processEvents();
        }

        void _processEvents()
        {
            std::vector<Event> events = _world.takeEvents();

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

        // The hero keeps walking while the key is being held, but only when it is safe: every attack needs a separate key press.
        void _repeatStep( const double deltaTime )
        {
            if ( _heldKey == fheroes2::Key::NONE || _world.state != RunState::PLAYING ) {
                return;
            }

            _repeatTime -= deltaTime;
            if ( _repeatTime > 0 ) {
                return;
            }

            // The remainder is kept, otherwise every step would be late by a part of a frame.
            _repeatTime = std::max( _repeatTime + stepDuration, 0.0 );

            const std::optional<Action> action = getAction( _heldKey, _world.hero.facing );
            if ( !action || action->type != ActionType::MOVE ) {
                return;
            }

            const std::vector<Actor *> enemies = _world.getVisibleEnemies();
            if ( std::any_of( enemies.begin(), enemies.end(), []( const Actor * enemy ) { return enemy->isAwake; } ) ) {
                return;
            }

            const Pos target = _world.hero.pos + action->direction;
            if ( _world.isOpaque( target ) || _world.floor.at( target ).type == TileType::CHASM || _world.getActorAt( target ) != nullptr || _world.areSpikesUp( target )
                 || _world.floor.at( target ).fire > 0 ) {
                return;
            }

            const int32_t hp = _world.hero.hp;
            _act( *action );

            if ( _world.hero.hp < hp ) {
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
}

fheroes2::GameMode Dungeon::play()
{
    const ScreenMode screenMode;
    resetCanvas();

    Cursor::Get().SetThemes( Cursor::POINTER );

    // Every frame must be shown for the same time to make the movement smooth.
    fheroes2::engine().setVSync( true );

    std::optional<HeroType> heroType = showHeroSelection();

    while ( heroType ) {
        Run run( *heroType );
        const RunResult result = run.play();

        if ( result == RunResult::LEAVE ) {
            break;
        }

        if ( result == RunResult::CHOOSE_HERO ) {
            heroType = showHeroSelection();
        }
    }

    fheroes2::engine().setVSync( Settings::Get().isVSyncEnabled() );

    // Nothing of the dungeon should stay on the borders of the main menu.
    fheroes2::Display::instance().fill( 0 );

    return fheroes2::GameMode::MAIN_MENU;
}
