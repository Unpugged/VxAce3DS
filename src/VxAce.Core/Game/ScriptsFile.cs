using System.IO.Compression;
using System.Text;
using VxAce.Core.Ruby;

namespace VxAce.Core.Game;

/// <param name="Index">Position in the script editor (load order).</param>
/// <param name="Name">Section name shown in the editor.</param>
/// <param name="Code">Ruby source.</param>
public sealed record ScriptSection(int Index, string Name, string Code)
{
    public int LineCount => Code.Length == 0 ? 0 : Code.Count(c => c == '\n') + 1;
}

/// <summary>Data/Scripts.rvdata2: a Marshal'd array of [id, name, zlib-compressed source].</summary>
public static class ScriptsFile
{
    public const string PathInGame = "Data/Scripts.rvdata2";

    public static IReadOnlyList<ScriptSection> Parse(byte[] rvdata2)
    {
        if (MarshalReader.Load(rvdata2) is not RubyArray root)
            throw new InvalidDataException("Scripts.rvdata2 isn't an array of script sections.");

        var sections = new List<ScriptSection>(root.Count);
        for (int i = 0; i < root.Count; i++)
        {
            if (root[i] is not RubyArray { Count: >= 3 } entry || entry[2] is not RubyString compressed)
                throw new InvalidDataException($"Script section {i} has an unexpected shape.");

            var name = (entry[1] as RubyString)?.Text ?? "";
            sections.Add(new ScriptSection(i, name, Inflate(compressed.Bytes)));
        }
        return sections;
    }

    private static string Inflate(byte[] data)
    {
        if (data.Length == 0) return "";
        using var z = new ZLibStream(new MemoryStream(data), CompressionMode.Decompress);
        using var ms = new MemoryStream();
        z.CopyTo(ms);
        var bytes = ms.ToArray();
        int start = bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF ? 3 : 0;
        return Encoding.UTF8.GetString(bytes, start, bytes.Length - start);
    }

    /// <summary>Section names of an unmodified VX Ace project's script list (English and Japanese editions).</summary>
    public static readonly HashSet<string> DefaultSectionNames = new(StringComparer.Ordinal)
    {
        "Vocab", "Sound", "Cache", "DataManager", "SceneManager", "BattleManager",
        "Game_Temp", "Game_System", "Game_Timer", "Game_Message", "Game_Switches", "Game_Variables",
        "Game_SelfSwitches", "Game_Screen", "Game_Picture", "Game_Pictures", "Game_BaseItem", "Game_Action",
        "Game_ActionResult", "Game_BattlerBase", "Game_Battler", "Game_Actor", "Game_Enemy", "Game_Actors",
        "Game_Unit", "Game_Party", "Game_Troop", "Game_Map", "Game_CommonEvent", "Game_CharacterBase",
        "Game_Character", "Game_Player", "Game_Follower", "Game_Followers", "Game_Vehicle", "Game_Event",
        "Game_Interpreter", "Sprite_Base", "Sprite_Character", "Sprite_Battler", "Sprite_Picture", "Sprite_Timer",
        "Spriteset_Weather", "Spriteset_Map", "Spriteset_Battle", "Window_Base", "Window_Selectable",
        "Window_Command", "Window_HorzCommand", "Window_Help", "Window_Gold", "Window_MenuCommand",
        "Window_MenuStatus", "Window_MenuActor", "Window_ItemCategory", "Window_ItemList", "Window_SkillCommand",
        "Window_SkillStatus", "Window_SkillList", "Window_EquipStatus", "Window_EquipCommand", "Window_EquipSlot",
        "Window_EquipItem", "Window_Status", "Window_SaveFile", "Window_ShopCommand", "Window_ShopBuy",
        "Window_ShopSell", "Window_ShopNumber", "Window_ShopStatus", "Window_NameEdit", "Window_NameInput",
        "Window_ChoiceList", "Window_NumberInput", "Window_KeyItem", "Window_Message", "Window_ScrollText",
        "Window_MapName", "Window_BattleLog", "Window_PartyCommand", "Window_ActorCommand", "Window_BattleStatus",
        "Window_BattleActor", "Window_BattleEnemy", "Window_BattleSkill", "Window_BattleItem",
        "Window_TitleCommand", "Window_GameEnd", "Window_DebugLeft", "Window_DebugRight", "Scene_Base",
        "Scene_Title", "Scene_Map", "Scene_MenuBase", "Scene_Menu", "Scene_ItemBase", "Scene_Item", "Scene_Skill",
        "Scene_Equip", "Scene_Status", "Scene_File", "Scene_Save", "Scene_Load", "Scene_End", "Scene_Shop",
        "Scene_Name", "Scene_Debug", "Scene_Battle", "Scene_Gameover", "Main",
    };
}
