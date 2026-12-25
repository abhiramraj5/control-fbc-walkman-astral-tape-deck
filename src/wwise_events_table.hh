#pragma once
// Verified Control (ep100/ep101) Wwise event names hashed at runtime via snd::getWwiseIDFromString().
// v0.6.0: SHUM 1/2 3D emitter, Jukebox emitter, arcade lifecycle, Ashtray Maze double-lock & Main Menu.

namespace cw::wwise_tbl
{
	inline constexpr const char* kProtectedMazeEvents[] = {
		"mus_maze_speed_reset",
		"mus_maze_speed_up",
		"pause_mus_diegetic_dlc01_jallujuna_001",
		"pause_mus_diegetic_dlc02_takecontrol_001",
		"play_cine_1_03_300_hiss_marshall_reveal_music",
		"play_env_m09_maze_open_001",
		"play_mus_diegetic_dlc01_jallujuna_001",
		"play_mus_diegetic_dlc02_takecontrol_001",
		"play_mus_jallujuna",
		"play_mus_research_maze",
		"resume_mus_diegetic_dlc01_jallujuna_001",
		"resume_mus_diegetic_dlc02_takecontrol_001",
		"stop_env_m09_maze_open_001",
		"stop_mus_diegetic_dlc01_jallujuna_001",
		"stop_mus_diegetic_dlc02_takecontrol_001",
		"stop_mus_jallujuna",
		"stop_mus_research_maze",
	};

	inline constexpr const char* kMenuEvents[] = {
		"pause_mus_menu",
		"play_menu_music_ahti",
		"play_menu_music_oldgods",
		"play_menu_music_potf",
		"play_mus_menu",
		"resume_mus_menu",
		"stop_mus_menu",
	};

	inline constexpr const char* kMatchEvents[] = {
		"play_env_awe_arcade_machine_loop_001",
		"stop_env_awe_arcade_machine_loop_001",
		"play_game_tell_awe_arcade_begin_transition_001",
		"play_game_tell_awe_arcade_enter_001",
		"play_game_tell_awe_arcade_death_001",
		"play_mus_expeditions_01",
	};
}
