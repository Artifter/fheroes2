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
#include <cassert>
#include <cstddef>
#include <ctime>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

#include "game_assets.h"
#include "army.h"
#include "army_troop.h"
#include "artifact.h"
#include "audio_manager.h"
#include "color.h"
#include "cursor.h"
#include "dialog.h"
#include "difficulty.h"
#include "dungeon_generator.h"
#include "game.h"
#include "game_hotkeys.h"
#include "game_io.h"
#include "game_mainmenu_ui.h"
#include "heroes.h"
#include "icn.h"
#include "image.h"
#include "kingdom.h"
#include "localevent.h"
#include "m82.h"
#include "maps.h"
#include "maps_fileinfo.h"
#include "maps_tiles.h"
#include "maps_tiles_helper.h"
#include "math_base.h"
#include "monster.h"
#include "players.h"
#include "race.h"
#include "rand.h"
#include "resource.h"
#include "save_format_version.h"
#include "screen.h"
#include "serialize.h"
#include "settings.h"
#include "tools.h"
#include "translations.h"
#include "ui_button.h"
#include "ui_dialog.h"
#include "ui_text.h"
#include "ui_tool.h"
#include "ui_window.h"
#include "world.h"

namespace
{
    constexpr int32_t floorCount{ 2 };
    constexpr int32_t stepsPerTorch{ 120 };

    constexpr uint32_t minBossCount{ 3 };
    constexpr uint32_t maxBossCount{ 7 };
    // One more ghost joins the boss for every such number of lost creatures.
    constexpr uint32_t creaturesPerGhost{ 12 };

    enum HeroClass : size_t
    {
        KNIGHT,
        BARBARIAN,
        OUTCAST
    };

    struct ClassInfo
    {
        const char * name;
        const char * description;
        int race;
        std::vector<std::pair<int, uint32_t>> army;
    };

    const std::array<ClassInfo, 3> & getClasses()
    {
        static const std::array<ClassInfo, 3> classes{
            { { gettext_noop( "Knight" ), gettext_noop( "On every floor, the first group you lose returns at half strength." ), Race::KNGT,
                { { Monster::PEASANT, 30 }, { Monster::ARCHER, 10 }, { Monster::PIKEMAN, 8 } } },
              { gettext_noop( "Barbarian" ), gettext_noop( "Every fight won gives +1 Attack until you take the stairs." ), Race::BARB,
                { { Monster::GOBLIN, 25 }, { Monster::ORC, 8 }, { Monster::WOLF, 5 } } },
              { gettext_noop( "Outcast" ), gettext_noop( "The first guard you sneak past on every floor does not notice you." ), Race::BARB,
                { { Monster::ROGUE, 20 }, { Monster::NOMAD, 8 } } } } };

        return classes;
    }

    struct Run
    {
        size_t heroClass{ KNIGHT };
        int32_t heroId{ Heroes::UNKNOWN };
        uint32_t seed{ 0 };

        // Floors are counted from 1.
        int32_t floor{ 0 };
        // The number of steps left before the torch burns out.
        int32_t torch{ 0 };
        int32_t steps{ 0 };

        int32_t stairsGuardTile{ -1 };
        int32_t fooledGuardTile{ -1 };

        // The ability of the hero's class can be used only once per floor.
        bool isAbilityUsed{ false };
        bool isTempleUsed{ false };
        int32_t attackBonus{ 0 };

        int32_t fightsWon{ 0 };
        uint32_t creaturesLost{ 0 };
        // Creatures that were lost on the current floor.
        std::map<int32_t, uint32_t> fallenCreatures;

        std::vector<int32_t> usedArtifacts;

        std::string lastEnemy;

        bool isStairsTaken{ false };
        bool isFinished{ false };
    };

    Run currentRun;

    double getStartingStrength( const size_t heroClass )
    {
        double strength = 0;
        for ( const auto & [monsterId, count] : getClasses()[heroClass].army ) {
            strength += Monster( monsterId ).GetMonsterStrength() * count;
        }

        return strength;
    }

    // Every artifact can be found only once.
    int32_t takeArtifact( const std::vector<int32_t> & artifacts, Rand::PCG32 & gen )
    {
        std::vector<int32_t> available;
        std::copy_if( artifacts.begin(), artifacts.end(), std::back_inserter( available ), []( const int32_t id ) {
            return std::find( currentRun.usedArtifacts.begin(), currentRun.usedArtifacts.end(), id ) == currentRun.usedArtifacts.end();
        } );

        const int32_t result = Rand::GetWithGen( available.empty() ? artifacts : available, gen );
        currentRun.usedArtifacts.push_back( result );

        return result;
    }

    Heroes * getHero()
    {
        const auto & heroes = world.GetKingdom( PlayerColor::BLUE ).GetHeroes();
        return heroes.empty() ? nullptr : heroes.front();
    }

    uint32_t getBossCount()
    {
        return std::min( minBossCount + currentRun.creaturesLost / creaturesPerGhost, maxBossCount );
    }

    void updateBoss()
    {
        if ( currentRun.floor != floorCount ) {
            return;
        }

        Maps::Tile & tile = world.getTile( currentRun.stairsGuardTile );
        if ( tile.getMainObjectType() == MP2::OBJ_MONSTER ) {
            Maps::setMonsterCountOnTile( tile, getBossCount() );
        }
    }

    void replaceNumber( std::string & text, const char * pattern, const int32_t value )
    {
        StringReplace( text, pattern, value );
    }

    // Returns false if the player does not want to start a run.
    bool selectHero()
    {
        const auto & classes = getClasses();

        std::array<int32_t, 3> heroIds{ Heroes::LORDKILBURN, Heroes::THUNDAX, Heroes::THUNDAX };
        heroIds[KNIGHT] += static_cast<int32_t>( Rand::Get( 8 ) );
        heroIds[BARBARIAN] += static_cast<int32_t>( Rand::Get( 8 ) );
        heroIds[OUTCAST] += ( heroIds[BARBARIAN] - Heroes::THUNDAX + 1 + static_cast<int32_t>( Rand::Get( 7 ) ) ) % 9;

        const CursorRestorer cursorRestorer( true, Cursor::POINTER );

        fheroes2::Display & display = fheroes2::Display::instance();
        fheroes2::StandardWindow window( 560, 340, true, display );
        const fheroes2::Rect & area = window.activeArea();

        const fheroes2::Text title( _( "The Dungeon" ), fheroes2::FontType::largeWhite() );
        title.draw( area.x + ( area.width - title.width() ) / 2, area.y + 14, display );

        const fheroes2::Text question( _( "Who will go down?" ), fheroes2::FontType::normalWhite() );
        question.draw( area.x + ( area.width - question.width() ) / 2, area.y + 52, display );

        const int32_t columnWidth = area.width / 3;
        std::array<fheroes2::Rect, 3> portraits;

        for ( size_t i = 0; i < classes.size(); ++i ) {
            const int32_t columnX = area.x + static_cast<int32_t>( i ) * columnWidth;

            const fheroes2::Sprite & portrait = Heroes::GetPortrait( heroIds[i], PORT_BIG );
            portraits[i] = { columnX + ( columnWidth - portrait.width() ) / 2, area.y + 82, portrait.width(), portrait.height() };
            fheroes2::Blit( portrait, display, portraits[i].x, portraits[i].y );

            const fheroes2::Text name( _( classes[i].name ), fheroes2::FontType::normalYellow() );
            name.draw( columnX + ( columnWidth - name.width() ) / 2, area.y + 184, display );

            const fheroes2::Text description( _( classes[i].description ), fheroes2::FontType::smallWhite() );
            description.draw( columnX + 8, area.y + 204, columnWidth - 16, display );

            const auto & army = classes[i].army;
            const int32_t troopWidth = 48;
            int32_t troopX = columnX + ( columnWidth - troopWidth * static_cast<int32_t>( army.size() ) ) / 2;
            for ( const auto & [monsterId, count] : army ) {
                const fheroes2::Sprite & monster = Assets::getImage( ICN::MONS32, Monster( monsterId ).GetSpriteIndex() );
                fheroes2::Blit( monster, display, troopX + ( troopWidth - monster.width() ) / 2, area.y + 284 - monster.height() );

                const fheroes2::Text countText( std::to_string( count ), fheroes2::FontType::smallWhite() );
                countText.draw( troopX + ( troopWidth - countText.width() ) / 2, area.y + 287, display );
                troopX += troopWidth;
            }
        }

        fheroes2::Button buttonOk;
        fheroes2::Button buttonCancel;
        window.renderOkayCancelButtons( buttonOk, buttonCancel );

        // The frame is drawn around the portrait of the selected hero.
        const auto drawSelection = [&display, &portraits]( const size_t selected ) {
            for ( size_t i = 0; i < portraits.size(); ++i ) {
                const fheroes2::Rect & roi = portraits[i];
                const uint8_t color = ( i == selected ) ? fheroes2::GetColorId( 255, 255, 0 ) : fheroes2::GetColorId( 40, 30, 20 );
                fheroes2::DrawRect( display, { roi.x - 1, roi.y - 1, roi.width + 2, roi.height + 2 }, color );
                fheroes2::DrawRect( display, { roi.x - 2, roi.y - 2, roi.width + 4, roi.height + 4 }, color );
            }
        };

        size_t selected = KNIGHT;
        drawSelection( selected );

        display.render( window.totalArea() );

        LocalEvent & le = LocalEvent::Get();
        while ( le.HandleEvents() ) {
            buttonOk.drawOnState( le.isMouseLeftButtonPressedAndHeldInArea( buttonOk.area() ) );
            buttonCancel.drawOnState( le.isMouseLeftButtonPressedAndHeldInArea( buttonCancel.area() ) );

            if ( le.MouseClickLeft( buttonCancel.area() ) || Game::HotKeyPressEvent( Game::HotKeyEvent::DEFAULT_CANCEL ) ) {
                return false;
            }

            if ( le.MouseClickLeft( buttonOk.area() ) || Game::HotKeyPressEvent( Game::HotKeyEvent::DEFAULT_OKAY ) ) {
                currentRun = {};
                currentRun.heroClass = selected;
                currentRun.heroId = heroIds[selected];
                currentRun.seed = Rand::Get( 1, 1000000000 );
                return true;
            }

            for ( size_t i = 0; i < portraits.size(); ++i ) {
                const fheroes2::Rect column{ area.x + static_cast<int32_t>( i ) * columnWidth, area.y + 80, columnWidth, 220 };
                if ( i != selected && le.MouseClickLeft( column ) ) {
                    selected = i;
                    drawSelection( selected );
                    display.render( window.totalArea() );
                }
            }
        }

        return false;
    }

    // Returns true if the player wants to try again.
    bool showResults( const bool isVictory )
    {
        std::string text;
        if ( isVictory ) {
            text = _( "The Hungry Dead are gone and you climb back into the sunlight. You have beaten the dungeon!" );
        }
        else {
            text = _( "You died on floor %{floor}, killed by: %{enemy}." );
            replaceNumber( text, "%{floor}", currentRun.floor );
            StringReplace( text, "%{enemy}", currentRun.lastEnemy );
        }

        text += "\n\n";
        text += _( "Steps: %{steps}\nFights won: %{fights}\nCreatures lost: %{lost}" );
        replaceNumber( text, "%{steps}", currentRun.steps );
        replaceNumber( text, "%{fights}", currentRun.fightsWon );
        replaceNumber( text, "%{lost}", static_cast<int32_t>( currentRun.creaturesLost ) );
        text += "\n\n";
        text += _( "Do you want to go down again?" );

        const fheroes2::CustomImageDialogElement portrait( Heroes::GetPortrait( currentRun.heroId, PORT_BIG ) );
        AudioManager::PlaySound( isVictory ? M82::GOODLUCK : M82::BADLUCK );

        return fheroes2::showStandardTextMessage( isVictory ? _( "Victory!" ) : _( "You are dead" ), std::move( text ), Dialog::YES | Dialog::NO, { &portrait } )
               == Dialog::YES;
    }
}

bool Dungeon::isActive()
{
    return Settings::Get().IsGameType( Game::TYPE_DUNGEON );
}

fheroes2::GameMode Dungeon::startRun()
{
    if ( !Settings::Get().isPriceOfLoyaltySupported() ) {
        fheroes2::showStandardTextMessage( _( "The Dungeon" ), _( "This mode requires \"The Price of Loyalty\" game assets." ), Dialog::OK );
        return fheroes2::GameMode::MAIN_MENU;
    }

    fheroes2::drawMainMenuScreen();

    if ( !selectHero() ) {
        return fheroes2::GameMode::MAIN_MENU;
    }

    return enterNextFloor();
}

fheroes2::GameMode Dungeon::enterNextFloor()
{
    const bool isFirstFloor = ( currentRun.floor == 0 );

    // The world is going to be recreated so everything that belongs to the hero must be kept here.
    RWStreamBuf heroData;
    heroData.setBigendian( true );
    Funds funds( Resource::GOLD, 500 );

    if ( !isFirstFloor ) {
        const Heroes * hero = getHero();
        if ( hero == nullptr ) {
            assert( 0 );
            return fheroes2::GameMode::MAIN_MENU;
        }

        heroData << *hero;
        funds = hero->GetKingdom().GetFunds();
    }

    ++currentRun.floor;
    currentRun.torch = stepsPerTorch;
    currentRun.fooledGuardTile = -1;
    currentRun.isAbilityUsed = false;
    currentRun.isTempleUsed = false;
    currentRun.attackBonus = 0;
    currentRun.fallenCreatures.clear();
    currentRun.isStairsTaken = false;

    static const std::vector<int32_t> firstArtifacts{ Artifact::THUNDER_MACE, Artifact::GIANT_FLAIL, Artifact::ARMORED_GAUNTLETS, Artifact::DEFENDER_HELM };
    static const std::vector<int32_t> commonArtifacts{ Artifact::POWER_AXE,     Artifact::STEALTH_SHIELD, Artifact::MEDAL_VALOR,       Artifact::MEDAL_COURAGE,
                                                       Artifact::MEDAL_HONOR,   Artifact::RABBIT_FOOT,    Artifact::GOLDEN_HORSESHOE, Artifact::GAMBLER_LUCKY_COIN,
                                                       Artifact::TELESCOPE };
    static const std::vector<int32_t> rareArtifacts{ Artifact::DRAGON_SWORD, Artifact::DIVINE_BREASTPLATE, Artifact::SPIKED_HELM, Artifact::SPIKED_SHIELD,
                                                     Artifact::GOLDEN_BOW,   Artifact::FOUR_LEAF_CLOVER };

    const ClassInfo & classInfo = getClasses()[currentRun.heroClass];
    const double startingStrength = getStartingStrength( currentRun.heroClass );

    Rand::PCG32 gen( currentRun.seed + static_cast<uint32_t>( currentRun.floor ) );

    FloorConfig config;
    config.seed = Rand::GetWithGen( 1, 1000000000, gen );
    config.floor = currentRun.floor;
    config.isLastFloor = ( currentRun.floor == floorCount );
    config.race = classInfo.race;
    config.guardStrength = startingStrength * ( isFirstFloor ? 0.45 : 0.7 );
    config.hunterStrength = Monster( Monster::GHOST ).GetMonsterStrength() * ( isFirstFloor ? 1 : 2 );
    config.firstArtifact = isFirstFloor ? takeArtifact( firstArtifacts, gen ) : 0;
    config.guardedArtifact = takeArtifact( commonArtifacts, gen );
    config.soldArtifact = takeArtifact( rareArtifacts, gen );
    config.vaultArtifacts = { takeArtifact( rareArtifacts, gen ), takeArtifact( commonArtifacts, gen ) };

    Floor floor = generateFloor( config );
    if ( floor.map.tiles.empty() ) {
        return fheroes2::GameMode::MAIN_MENU;
    }

    currentRun.stairsGuardTile = floor.stairsGuardTile;

    floor.map.name = getFloorText();

    Maps::FileInfo mapInfo;
    if ( !mapInfo.loadResurrectionMap( floor.map, "" ) ) {
        assert( 0 );
        return fheroes2::GameMode::MAIN_MENU;
    }

    Settings & conf = Settings::Get();
    conf.setCurrentMapInfo( std::move( mapInfo ) );
    conf.SetGameDifficulty( Difficulty::NORMAL );
    conf.GetPlayers().SetStartGame();
    // This call also removes the information about the previous game.
    conf.SetGameType( Game::TYPE_DUNGEON );

    if ( !world.loadMapFormat( floor.map, currentRun.heroId ) ) {
        assert( 0 );
        return fheroes2::GameMode::MAIN_MENU;
    }

    Heroes * hero = getHero();
    if ( hero == nullptr ) {
        assert( 0 );
        return fheroes2::GameMode::MAIN_MENU;
    }

    if ( isFirstFloor ) {
        Army & army = hero->GetArmy();
        army.Clean();
        for ( const auto & [monsterId, count] : classInfo.army ) {
            army.JoinTroop( Monster( monsterId ), count, true );
        }
    }
    else {
        const fheroes2::Point center = hero->GetCenter();

        Game::SetVersionOfCurrentSaveFile( CURRENT_FORMAT_VERSION );
        heroData >> *hero;
        hero->resetMapState( center );
        hero->SetSpellPoints( std::max( hero->GetSpellPoints(), hero->GetMaxSpellPoints() ) );
    }

    Kingdom & kingdom = hero->GetKingdom();
    kingdom.OddFundsResource( kingdom.GetFunds() );
    kingdom.AddFundsResource( funds );

    for ( int32_t i = 0; i < world.w() * world.h(); ++i ) {
        Maps::Tile & tile = world.getTile( i );

        switch ( tile.getMainObjectType( false ) ) {
        case MP2::OBJ_ARTIFACT:
            tile.metadata()[2]
                = static_cast<uint32_t>( i == floor.soldArtifactTile ? Maps::ArtifactCaptureCondition::PAY_2000_GOLD : Maps::ArtifactCaptureCondition::NO_CONDITIONS );
            break;
        case MP2::OBJ_TREASURE_CHEST:
            tile.metadata()[0] = Artifact::UNKNOWN;
            tile.metadata()[1] = Rand::GetWithGen( 2, 3, gen ) * 500;
            break;
        case MP2::OBJ_ARCHER_HOUSE:
            Maps::setMonsterCountOnTile( tile, isFirstFloor ? 6 : 9 );
            break;
        default:
            break;
        }
    }

    updateBoss();

    return fheroes2::GameMode::START_GAME;
}

void Dungeon::onFloorEntered()
{
    if ( currentRun.floor == 1 ) {
        fheroes2::showStandardTextMessage(
            _( "The Crypt" ),
            _( "Find the stairs: they are guarded. Beat the Hungry Dead at the end of floor 2 to win. Your torch lasts 120 steps. If you die, everything is lost." ),
            Dialog::OK );
    }
    else {
        fheroes2::showStandardTextMessage( getFloorText(),
                                           _( "You light a new torch. The Hungry Dead guard the way out: the more creatures you lose, the more of them will wait for you." ),
                                           Dialog::OK );
    }
}

fheroes2::GameMode Dungeon::checkRunState()
{
    if ( currentRun.isStairsTaken ) {
        return fheroes2::GameMode::DUNGEON_NEXT_FLOOR;
    }

    const bool isDead = ( getHero() == nullptr );
    if ( isDead || currentRun.isFinished ) {
        return showResults( !isDead ) ? fheroes2::GameMode::NEW_DUNGEON : fheroes2::GameMode::MAIN_MENU;
    }

    return fheroes2::GameMode::CANCEL;
}

fheroes2::GameMode Dungeon::leaveRun()
{
    return fheroes2::showStandardTextMessage( _( "The Dungeon" ), _( "Do you want to leave the dungeon? This run will be lost: it cannot be saved yet." ),
                                              Dialog::YES | Dialog::NO )
                   == Dialog::YES
               ? fheroes2::GameMode::MAIN_MENU
               : fheroes2::GameMode::CANCEL;
}

void Dungeon::showRunInfo()
{
    std::string text = _( "There are no days here: walk as long as your torch burns." );
    text += "\n\n";
    text += getTorchText();
    text += '\n';
    text += _( "Fights won: %{fights}\nCreatures lost: %{lost}" );
    replaceNumber( text, "%{fights}", currentRun.fightsWon );
    replaceNumber( text, "%{lost}", static_cast<int32_t>( currentRun.creaturesLost ) );
    text += "\n\n";
    text += _( getClasses()[currentRun.heroClass].description );

    fheroes2::showStandardTextMessage( getFloorText(), std::move( text ), Dialog::OK );
}

void Dungeon::onHeroMoved( Heroes & hero )
{
    ++currentRun.steps;

    if ( currentRun.torch == 0 ) {
        return;
    }

    --currentRun.torch;

    if ( currentRun.torch == 0 ) {
        hero.SetMove( false );
        AudioManager::PlaySound( M82::KILLFADE );
        fheroes2::showStandardTextMessage( _( "Darkness" ), _( "Your torch has burned out. You can see only one step ahead." ), Dialog::OK );
    }
}

int32_t Dungeon::getScoutingDistance( const int32_t distance )
{
    // Rooms are big so the hero should see more than usual.
    return currentRun.torch > 0 ? distance + 2 : 1;
}

int32_t Dungeon::getAttackBonus()
{
    return currentRun.attackBonus;
}

bool Dungeon::isGuardIgnoringHero( const int32_t guardTile )
{
    if ( currentRun.heroClass != OUTCAST || ( currentRun.floor == floorCount && guardTile == currentRun.stairsGuardTile ) ) {
        return false;
    }

    if ( !currentRun.isAbilityUsed ) {
        currentRun.isAbilityUsed = true;
        currentRun.fooledGuardTile = guardTile;
    }

    return currentRun.fooledGuardTile == guardTile;
}

void Dungeon::onStairsVisited( Heroes & hero )
{
    if ( currentRun.floor == floorCount ) {
        currentRun.isFinished = true;
        return;
    }

    if ( fheroes2::showStandardTextMessage( _( "Stairs" ), _( "The stairs lead down into the dark. You will not be able to return. Do you want to go down?" ),
                                            Dialog::YES | Dialog::NO )
         != Dialog::YES ) {
        return;
    }

    // The hero gets a new level on every floor.
    hero.IncreaseExperience( Heroes::GetExperienceFromLevel( hero.GetLevel() ) - hero.GetExperience() );

    currentRun.isStairsTaken = true;
}

void Dungeon::onTempleVisited( Heroes & hero )
{
    if ( currentRun.isTempleUsed || currentRun.fallenCreatures.empty() ) {
        return;
    }

    std::string text = _( "The temple returns half of the creatures you have lost on this floor:" );
    text += '\n';

    bool isAnyoneBack = false;
    for ( const auto & [monsterId, count] : currentRun.fallenCreatures ) {
        const Troop troop( Monster( monsterId ), ( count + 1 ) / 2 );
        if ( hero.GetArmy().JoinTroop( troop ) ) {
            text += '\n' + std::to_string( troop.GetCount() ) + ' ' + troop.GetPluralName( troop.GetCount() );
            isAnyoneBack = true;
        }
    }

    if ( !isAnyoneBack ) {
        return;
    }

    currentRun.isTempleUsed = true;
    currentRun.fallenCreatures.clear();

    fheroes2::showStandardTextMessage( _( "Temple" ), std::move( text ), Dialog::OK );
}

std::map<int32_t, uint32_t> Dungeon::countCreatures( const Army & army )
{
    std::map<int32_t, uint32_t> creatures;
    for ( size_t i = 0; i < army.Size(); ++i ) {
        const Troop * troop = army.GetTroop( i );
        if ( troop != nullptr && troop->isValid() ) {
            creatures[troop->GetID()] += troop->GetCount();
        }
    }

    return creatures;
}

void Dungeon::onBattleFinished( Heroes & hero, const std::map<int32_t, uint32_t> & creaturesBeforeBattle, const std::string & enemyName, const bool isVictory )
{
    currentRun.lastEnemy = enemyName;

    if ( !isVictory ) {
        return;
    }

    ++currentRun.fightsWon;

    if ( currentRun.heroClass == BARBARIAN ) {
        ++currentRun.attackBonus;
    }

    const std::map<int32_t, uint32_t> creaturesAfterBattle = countCreatures( hero.GetArmy() );

    for ( const auto & [monsterId, countBefore] : creaturesBeforeBattle ) {
        const auto iter = creaturesAfterBattle.find( monsterId );
        const uint32_t countAfter = ( iter == creaturesAfterBattle.end() ) ? 0 : iter->second;
        if ( countAfter >= countBefore ) {
            continue;
        }

        uint32_t lost = countBefore - countAfter;
        currentRun.creaturesLost += lost;

        if ( currentRun.heroClass == KNIGHT && countAfter == 0 && !currentRun.isAbilityUsed ) {
            const Troop troop( Monster( monsterId ), ( countBefore + 1 ) / 2 );
            if ( hero.GetArmy().JoinTroop( troop ) ) {
                currentRun.isAbilityUsed = true;
                lost -= troop.GetCount();

                std::string text = _( "Loyal to the Knight, %{count} %{monster} return to the army." );
                replaceNumber( text, "%{count}", static_cast<int32_t>( troop.GetCount() ) );
                StringReplace( text, "%{monster}", troop.GetPluralName( troop.GetCount() ) );
                fheroes2::showStandardTextMessage( _( "Knight" ), std::move( text ), Dialog::OK );
            }
        }

        if ( lost > 0 ) {
            currentRun.fallenCreatures[monsterId] += lost;
        }
    }

    updateBoss();
}

std::string Dungeon::getFloorText()
{
    std::string text = _( "Floor %{floor} of %{count}" );
    replaceNumber( text, "%{floor}", currentRun.floor );
    replaceNumber( text, "%{count}", floorCount );
    return text;
}

std::string Dungeon::getTorchText()
{
    if ( currentRun.torch == 0 ) {
        return _( "Torch: out" );
    }

    std::string text = _( "Torch: %{steps}" );
    replaceNumber( text, "%{steps}", currentRun.torch );
    return text;
}
