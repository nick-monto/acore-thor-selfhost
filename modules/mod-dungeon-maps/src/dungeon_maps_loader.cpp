/*
 * mod-dungeon-maps loader.
 *
 * The playerbots fork auto-globs every module's sources into one library and
 * looks up a loader symbol derived from the folder name: for folder
 * "mod-dungeon-maps" that symbol is exactly
 * "Addmod_dungeon_mapsScripts" (the dash becomes an underscore). It must
 * exist and call our real registration function.
 */

void AddDungeonMapsScripts();

void Addmod_dungeon_mapsScripts()
{
    AddDungeonMapsScripts();
}
