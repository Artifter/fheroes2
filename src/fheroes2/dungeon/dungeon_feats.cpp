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

#include "dungeon_feats.h"

#include <algorithm>
#include <string>

#include "artifact.h"
#include "dungeon_items.h"
#include "dungeon_records.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    int32_t getItemByArtifact( const int32_t artifactId )
    {
        const std::vector<ItemInfo> & items = getItems();
        const auto iter = std::find_if( items.begin(), items.end(), [artifactId]( const ItemInfo & item ) { return item.artifactId == artifactId; } );
        return iter != items.end() ? iter->id : 0;
    }

    std::vector<FeatInfo> createFeats()
    {
        std::vector<FeatInfo> feats;

        const auto addHero = [&feats]( const char * id, const HeroType hero, const char * goal ) -> FeatInfo & {
            FeatInfo info;
            info.id = id;
            info.goal = goal;
            info.hero = hero;

            feats.push_back( info );
            return feats.back();
        };

        // Artifacts are found by their images, because their numbers in the list can change.
        const auto addItem = [&feats]( const char * id, const int32_t artifactId, const char * goal ) -> FeatInfo & {
            FeatInfo info;
            info.id = id;
            info.goal = goal;
            info.itemId = getItemByArtifact( artifactId );

            feats.push_back( info );
            return feats.back();
        };

        addHero( "floor", HeroType::VAMPIRE, gettext_noop( "Reach floor 3." ) ).isDone
            = []( const World & world, const RunTracker & /* unused */ ) { return world.depth >= 3; };

        addHero( "turn", HeroType::ROGUE, gettext_noop( "Kill 3 enemies in one turn." ) ).isDone
            = []( const World & /* unused */, const RunTracker & tracker ) { return tracker.killsInTurn >= 3; };

        addHero( "artifacts", HeroType::MAGE, gettext_noop( "Carry 12 artifacts." ) ).isDone
            = []( const World & world, const RunTracker & /* unused */ ) { return world.items.size() >= 12; };

        addItem( "wall", Artifact::ENDLESS_POUCH_SULFUR, gettext_noop( "Break a cracked wall." ) ).isDone
            = []( const World & /* unused */, const RunTracker & tracker ) { return tracker.isWallBroken; };

        addItem( "chasm", Artifact::KINETIC_PENDANT, gettext_noop( "Throw an enemy into a chasm." ) ).isDone
            = []( const World & /* unused */, const RunTracker & tracker ) { return tracker.isEnemyThrownIntoChasm; };

        addItem( "gold", Artifact::ENDLESS_SACK_GOLD, gettext_noop( "Carry 400 gold." ) ).isDone
            = []( const World & world, const RunTracker & /* unused */ ) { return world.gold >= 400; };

        {
            FeatInfo & feat = addItem( "daily", Artifact::ENCHANTED_HOURGLASS, gettext_noop( "Finish a daily run, dead or alive." ) );
            feat.target = 1;
            feat.getTotal = []( const Records & records, const World * /* unused */ ) { return records.daily.isFinished ? 1 : 0; };
        }

        addItem( "darkness", Artifact::SKULLCAP, gettext_noop( "Kill an enemy after your torch has gone out." ) ).isDone
            = []( const World & /* unused */, const RunTracker & tracker ) { return tracker.isKillInDarkness; };

        {
            FeatInfo & feat = addItem( "kills", Artifact::PENDANT_DEATH, gettext_noop( "Kill 500 enemies in all runs together." ) );
            feat.target = 500;
            feat.getTotal = []( const Records & records, const World * world ) {
                int32_t kills = world != nullptr ? world->run.kills : 0;
                for ( const HeroRecord & record : records.heroes ) {
                    kills += record.totalKills;
                }
                return kills;
            };
        }

        addItem( "unhurt", Artifact::ULTIMATE_CLOAK, gettext_noop( "Kill 40 enemies in a row without losing health." ) ).isDone
            = []( const World & /* unused */, const RunTracker & tracker ) { return tracker.killsUnhurt >= 40; };

        addItem( "combo", Artifact::BALLISTA, gettext_noop( "Reach a combo of 15 kills." ) ).isDone
            = []( const World & world, const RunTracker & /* unused */ ) { return world.run.bestCombo >= 15; };

        addItem( "victory", Artifact::GOLDEN_GOOSE, gettext_noop( "Win with any creature." ) ).isDone
            = []( const World & world, const RunTracker & /* unused */ ) { return world.state == RunState::VICTORY; };

        {
            FeatInfo & feat = addItem( "victories", Artifact::FOREMOST_SCROLL, gettext_noop( "Win with 3 different creatures." ) );
            feat.target = 3;
            feat.getTotal = []( const Records & records, const World * /* unused */ ) {
                return static_cast<int32_t>( std::count_if( records.heroes.begin(), records.heroes.end(), []( const HeroRecord & record ) { return record.wins > 0; } ) );
            };
        }

        // The artifact could have been removed from the game.
        feats.erase( std::remove_if( feats.begin(), feats.end(), []( const FeatInfo & feat ) { return !feat.hero && feat.itemId == 0; } ), feats.end() );

        return feats;
    }
}

void Dungeon::RunTracker::update( const World & world, const std::vector<Event> & events )
{
    killsInTurn = world.run.kills - _lastKills;
    _lastKills = world.run.kills;

    if ( world.run.damageTaken != _lastDamageTaken ) {
        _lastDamageTaken = world.run.damageTaken;
        killsUnhurt = 0;
    }
    else {
        killsUnhurt += killsInTurn;
    }

    if ( killsInTurn > 0 && world.torch <= 0 ) {
        isKillInDarkness = true;
    }

    // Actors which were pushed into a chasm during this turn.
    std::vector<int32_t> falling;
    for ( const Event & event : events ) {
        switch ( event.type ) {
        case EventType::WALL_BROKEN:
            isWallBroken = true;
            break;
        case EventType::MOVE:
            if ( event.value == 2 && world.floor.at( event.to ).type == TileType::CHASM ) {
                falling.push_back( event.actorId );
            }
            break;
        case EventType::DEATH:
            if ( std::find( falling.begin(), falling.end(), event.actorId ) != falling.end() ) {
                isEnemyThrownIntoChasm = true;
            }
            break;
        default:
            break;
        }
    }
}

const std::vector<Dungeon::FeatInfo> & Dungeon::getFeats()
{
    static const std::vector<FeatInfo> feats = createFeats();
    return feats;
}

bool Dungeon::isFeatDone( const FeatInfo & feat )
{
    const std::vector<std::string> & done = getRecords().feats;
    return std::find( done.begin(), done.end(), feat.id ) != done.end();
}

const Dungeon::FeatInfo * Dungeon::getLock( const HeroType type )
{
    for ( const FeatInfo & feat : getFeats() ) {
        if ( feat.hero == type && !isFeatDone( feat ) ) {
            return &feat;
        }
    }

    return nullptr;
}

std::vector<int32_t> Dungeon::getLockedItems()
{
    std::vector<int32_t> items;
    for ( const FeatInfo & feat : getFeats() ) {
        if ( feat.itemId > 0 && !isFeatDone( feat ) ) {
            items.push_back( feat.itemId );
        }
    }

    return items;
}

std::vector<const Dungeon::FeatInfo *> Dungeon::checkFeats( const World & world, const RunTracker & tracker )
{
    Records & records = getRecords();
    // The result of a finished run is already a part of the records.
    const World * currentWorld = world.state == RunState::PLAYING ? &world : nullptr;

    std::vector<const FeatInfo *> result;
    for ( const FeatInfo & feat : getFeats() ) {
        const bool isReached
            = ( feat.isDone != nullptr && feat.isDone( world, tracker ) ) || ( feat.getTotal != nullptr && feat.getTotal( records, currentWorld ) >= feat.target );
        if ( isReached && !isFeatDone( feat ) ) {
            records.feats.emplace_back( feat.id );
            result.push_back( &feat );
        }
    }

    if ( !result.empty() ) {
        saveRecords();
    }

    return result;
}
