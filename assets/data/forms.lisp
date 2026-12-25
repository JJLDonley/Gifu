;; Data-driven forms: the settings and new-game dialogs.
;;   (form NAME :title I18N-KEY :fallback "Text" (section ...) ...)
;;   (section TITLE-KEY :fallback "Text" field...)
;; Fields bind to config keys (the field table in src/app/config.c):
;;   (bool KEY :label I18N-KEY :fallback "Text")
;;   (number KEY :min N :max N :step N :format "%.1f" [:zero I18N-KEY [:zero_value N]] ...)
;;       range defaults to the field's; :zero labels the "unset" value (0 or :zero_value) e.g. "from .cfg"
;;   (command ID)  a button that runs a registered command (e.g. view.theme_editor)
;;   (form NAME :tabs ...) shows one section at a time, with the section titles as tabs
;;   (choice KEY :columns N [:source themes|engines] (option VALUE "Label") ...)
;;     :dropdown instead of :columns: one button that opens the options as a list
;;   (text KEY :placeholder "Text" [:secret] ...)
;;       :secret shows stars with a Show / Hide button beside the field (an address or key not to be read off the screen)
;;   (keymap)      the key bindings editor (Settings -> Keys)
;;   (custom_engines)  the user's own engines: the list, and the form that adds one (Settings -> Custom engines)
;; Changes apply immediately (settings) or when the dialog's action runs.

(form settings :tabs :title command.view.settings :fallback Settings
  (section settings.appearance :fallback Appearance
    (choice theme :source themes :dropdown :label label.theme :fallback Theme)
    (choice language :columns 3 :label settings.language :fallback Language
      (option en English)
      (option zh_CN "简体中文")
      (option zh_TW "繁體中文")
      (option ja "日本語")
      (option ko "한국어"))
    (number ui_scale :min 0.75 :max 2.0 :step 0.05 :format "%.2f×" :label settings.ui_scale :fallback "Interface scale")
    (bool toolbar.labels :label settings.toolbar_labels :fallback "Names instead of icons (analysis and play buttons)")
    (bool ui_scale_with_window :label settings.scale_with_window :fallback "Scale the interface with the window size")
    (bool popup_windows :label settings.popup_windows :fallback "Open pop-ups as separate windows")
    (command view.theme_editor)
    (command view.layout_editor))
  (section settings.board :fallback Board
    (bool board.show_coordinates :label command.view.coordinates :fallback Coordinates)
    (choice board.move_numbers :columns 5 :label command.view.move_numbers :fallback "Move numbers"
      (option -1 All) (option 1 "1") (option 5 "5") (option 10 "10") (option 0 None))
    (bool board.show_branches :label command.view.branches :fallback "Branch moves")
    (bool board.drag_stones :label settings.drag_stones :fallback "Drag stones to move them (edits the game)")
    ;; Pictures of assets/textures/boards and assets/textures/stones, over any theme ("theme": the theme's own).
    (choice board.picture :columns 3 :label settings.board_picture :fallback "Board picture"
      (option theme "Theme's") (option kaya Kaya) (option kaya-light "Light kaya"))
    (choice board.stone_pictures :columns 4 :label settings.stone_pictures :fallback "Stone pictures"
      (option theme "Theme's") (option shell "Slate and shell") (option soft Soft) (option sabaki Sabaki))
    (bool board.offset_stones :label settings.offset_stones :fallback "Stones slightly off their points")
    ;; A folder of assets/sounds: a stone placed, stones captured.
    (choice sound.set :columns 3 :label settings.sound_set :fallback "Stone sounds"
      (option vgs "Variant Go Server") (option sabaki Sabaki) (option none None))
    (number sound.volume :min 0 :max 1 :step 0.1 :format "%.1f" :label settings.sound_volume :fallback "Sound volume")
    (choice rules :columns 3 :label label.rules :fallback Rules
      (option chinese Chinese)
      (option japanese Japanese)
      (option korean Korean)
      (option aga AGA)
      (option new-zealand "New Zealand")
      (option tromp-taylor Tromp-Taylor)))
  (section settings.engine :fallback Engine
    (choice engine :source engines :dropdown :label settings.engine_profile :fallback "Engine profile")
    (choice engine2 :source engines :dropdown :label settings.engine2 :fallback "Second engine (compare / matches)")
    (text katago.remote_url :when "engine=katago-remote|engine2=katago-remote|ai.engine=katago-remote" :secret
          :placeholder "wss://..." :label settings.remote_url :fallback "Remote address")
    (number katago.remote_parallel :when "engine=katago-remote|engine2=katago-remote|ai.engine=katago-remote" :min 1 :max 16 :step 1 :format "%.0f"
            :label settings.remote_parallel :fallback "Remote positions at once")
    (number engine.max_processes :min 1 :max 4 :step 1 :format "%.0f" :label settings.max_processes :fallback "KataGo processes at once (GPU memory)"))
  ;; Engines of the user's own, each a name and the command that starts it (<config_dir>/custom_engines.kv).
  (section custom.title :fallback "Custom engines"
    (custom_engines))
  ;; KataGo launch settings (-override-config); 0 keeps the value from the engine's .cfg file.
  (section settings.katago :fallback KataGo
    ;; Engine -> Download engines adds networks of other sizes (blocks).
    (choice katago.network :source networks :dropdown :label settings.network :fallback "Network")
    (choice katago.human_network :source human_networks :dropdown :label settings.human_network :fallback "Human network")
    (number katago.search_threads :step 1 :format "%.0f" :zero settings.cfg_default :label settings.search_threads :fallback "Search threads")
    (number katago.max_visits :step 100 :format "%.0f" :zero settings.cfg_default :label settings.max_visits :fallback "Max visits per engine move")
    (number katago.gpu :step 1 :format "%.0f" :zero_value -1 :zero settings.auto :label settings.gpu :fallback "GPU (device number)")
    (number katago.nn_batch :step 8 :format "%.0f" :zero settings.cfg_default :label settings.nn_batch :fallback "Neural net batch size")
    (number katago.nn_cache_power :step 1 :format "2^%.0f" :zero settings.cfg_default :label settings.nn_cache :fallback "Neural net cache (positions)")
    (number katago.analysis_threads :step 1 :format "%.0f" :label settings.analysis_threads :fallback "Game analysis: positions in parallel")
    (number katago.analysis_search_threads :step 1 :format "%.0f" :label settings.analysis_search_threads :fallback "Game analysis: threads per position")
    (text katago.overrides :placeholder "key=value, key=value" :label settings.overrides :fallback "More (KataGo keys)"))
  ;; AI play: which engine plays against you, how, and how long it thinks.
  ;; (:when "key=value" shows a field only while that setting has that value.)
  (section settings.ai :fallback "AI play"
    (choice ai.engine :source opponents :dropdown :label settings.opponent :fallback "AI opponent")
    ;; Styles need KataGo's analysis, so they are for the engine that analyses.
    ;; Human-like: KataGo's human network at the strength below. The others choose, among
    ;; KataGo's moves that lose at most a point, the one that fits the style (app/ai_style.h).
    (choice ai.style :when "ai.engine=" :columns 3 :label settings.ai_style :fallback "How it plays"
      (option strongest "Full strength")
      (option human "Human-like")
      (option territorial "Territorial")
      (option influence "Influence")
      (option fighting "Fighting")
      (option calm "Calm"))
    (choice ai.human_profile :when "ai.engine=,ai.style=human|ai.engine=katago-human|ai.engine=katago-human-cuda" :dropdown :label settings.ai_human_rank :fallback "Human-like: plays like"
      (option rank_20k 20k) (option rank_15k 15k) (option rank_10k 10k) (option rank_7k 7k) (option rank_5k 5k)
      (option rank_3k 3k) (option rank_1k 1k) (option rank_1d 1d) (option rank_3d 3d) (option rank_5d 5d)
      (option rank_7d 7d) (option rank_9d 9d) (option proyear_2023 "Pro 2023"))
    (number ai.seconds_per_move :max 60 :step 1 :format "%.0f s" :zero settings.no_clock :label settings.ai_time :fallback "Time per move")
    (number ai.max_visits :when "ai.engine=" :step 100 :format "%.0f" :zero settings.cfg_default :label settings.ai_visits :fallback "Visits per move")
    (bool ai.click_plays_ai :label settings.ai_click_plays :fallback "Clicks can play the AI's move"))
  (section settings.analysis :fallback Analysis
    ;; Human win rate widget: the players' strength on Fox ranks (Rendu 2023).
    (choice human_winrate.level :dropdown :label settings.human_winrate_level :fallback "Human win rate: players' strength (Fox)"
      (option -11 12k) (option -10 11k) (option -9 10k) (option -8 9k) (option -7 8k) (option -6 7k) (option -5 6k) (option -4 5k) (option -3 4k) (option -2 3k) (option -1 2k) (option 0 1k) (option 1 1d) (option 2 2d) (option 3 3d) (option 4 4d) (option 5 5d) (option 6 6d) (option 7 7d) (option 8 8d) (option 9 9d))
    (bool analysis.on_start :label settings.analyze_on_start :fallback "Analyze on start")
    (bool analysis.show_candidates :label command.analysis.candidates :fallback Candidates)
    (bool analysis.show_ownership :label command.analysis.ownership :fallback Territory)
    (bool analysis.show_human_policy :label command.analysis.human_policy :fallback "Human moves")
    (choice analysis.human_profile :dropdown :label settings.overlay_rank :fallback "Human moves: strength shown"
      (option rank_20k 20k) (option rank_15k 15k) (option rank_10k 10k) (option rank_7k 7k) (option rank_5k 5k)
      (option rank_3k 3k) (option rank_1k 1k) (option rank_1d 1d) (option rank_3d 3d) (option rank_5d 5d)
      (option rank_7d 7d) (option rank_9d 9d) (option proyear_2023 "Pro 2023"))
    (number analysis.max_candidates :step 1 :format "%.0f" :label settings.max_candidates :fallback "Candidates shown")
    (number analysis.interval_cs :step 5 :format "%.0f cs" :label settings.interval :fallback "Update interval")
    (number analysis.game_visits :min 50 :max 5000 :step 50 :format "%.0f" :label settings.game_visits :fallback "Game analysis visits")
    (number analysis.max_visits :min 0 :max 1000000 :step 500 :format "%.0f" :label settings.max_visits :fallback "Stop analysing a position at (visits, 0 = never)")
    ;; Saving: automatic (to the game's file, or <config_dir>/autosave for new games).
    (bool sgf.autosave :label settings.autosave :fallback "Save games automatically (with their analysis)")
    (number sgf.autosave_seconds :step 10 :format "%.0f s" :label settings.autosave_seconds :fallback "Save analysis changes at most every")
    ;; Saved games also carry the analysis in other programs' formats.
    ;; Analysis -> Tsumego frame (F).
    (choice tsumego.attacker :columns 3 :label settings.tsumego_attacker :fallback "Tsumego frame: attacker"
      (option auto "Detect")
      (option black "Black")
      (option white "White"))
    (number tsumego.margin :step 1 :format "%.0f lines" :label settings.tsumego_margin :fallback "Tsumego frame: empty lines around the problem")
    (choice tsumego.ko_threats :columns 4 :label settings.tsumego_ko_threats :fallback "Tsumego frame: ko threat for"
      (option none "Nobody")
      (option attacker "Attacker")
      (option defender "Defender")
      (option both "Both")))
  ;; Game -> Sync board from screen: follows a board shown by another program.
  ;; Every cut-off that classifies or hides data (user feedback 2026-11-25: full customisation of data thresholds).
  (section settings.thresholds :fallback Thresholds
    (number display.human_min_pct :min 0 :max 50 :step 0.5 :format "%.1f %" :label settings.human_min_pct :fallback "Human moves: show moves a player of that rank plays at least")
    (number display.human_min_relative_pct :min 0 :max 100 :step 1 :format "%.0f %" :label settings.human_min_relative_pct :fallback "Human moves: and at least this share of the most likely move")
    (number display.candidate_min_pct :min 0 :max 50 :step 0.5 :format "%.1f %" :label settings.candidate_min_pct :fallback "Candidates after the 3rd: at least this share of the best move's visits")
    (number display.ownership_min_pct :min 0 :max 100 :step 5 :format "%.0f %" :label settings.ownership_min_pct :fallback "Territory: mark points owned at least")
    (number display.move_list_min_loss :min 0 :max 50 :step 0.5 :format "%.1f %" :label settings.move_list_min_loss :fallback "Move list: show win-rate losses from")
    (number estimate.secure_pct :min 5 :max 100 :step 5 :format "%.0f %" :label settings.estimate_secure :fallback "Estimate: decided (dead stones) from ownership")
    (number estimate.likely_pct :min 0 :max 100 :step 5 :format "%.0f %" :label settings.estimate_likely :fallback "Estimate: likely territory from ownership")
    (text report.winrate_limits :placeholder "2,5,10,20" :label settings.winrate_limits :fallback "Win-rate loss levels (%; 3rd = blunder)")
    (text report.score_limits :placeholder "0.5,2,5,10" :label settings.score_limits :fallback "Point loss levels (2nd = mistake colour, 3rd = bad)")
    (number report.match_moves :min 1 :max 361 :step 1 :format "%.0f" :label settings.match_moves :fallback "Match: one of KataGo's top moves")
    (number report.match_percent :min 0 :max 100 :step 1 :format "%.0f %" :label settings.match_percent :fallback "Match: with at least this share of the best move's visits")
    (number report.unlikely_pct :min 0 :max 50 :step 0.5 :format "%.1f %" :label settings.unlikely_pct :fallback "Report: a move is unlikely for the rank below")
    (number report.filter_winrate :min 0 :max 100 :step 1 :format "%.0f %" :label settings.filter_winrate :fallback "Mistakes list: win rate lost at least")
    (number report.filter_points :min 0 :max 100 :step 0.5 :format "%.1f" :label settings.filter_points :fallback "Mistakes list: points lost at least")
    (number report.phase_middle :min 1 :max 400 :step 5 :format "%.0f" :label settings.phase_middle :fallback "Middle game starts after move (19x19)")
    (number report.phase_end :min 2 :max 500 :step 5 :format "%.0f" :label settings.phase_end :fallback "Endgame starts after move (19x19)"))
  (section settings.sync :fallback BSync
    (choice sync.capture :columns 3 :label settings.sync_capture :fallback "Screen capture"
      (option auto "Automatic")
      (option dxgi "Windows")
      (option gdi "Windows (GDI)")
      (option x11 "X11")
      (option portal "Wayland portal")
      (option grim "grim (wlroots)")
      (option command "Command"))
    (text sync.capture_command :placeholder "grim -  /  spectacle -b -n -o %f" :label settings.sync_command :fallback "Capture command (PNG to stdout, or to %f)")
    (number sync.interval_ms :min 100 :max 5000 :step 100 :format "%.0f ms" :label settings.sync_interval :fallback "Time between captures"))
  ;; Analysis -> My profile: every game of yours in the folder, added up.
  (section settings.profile :fallback Profile
    (text profile.names :placeholder "J, my-ogs-name, my-fox-name" :label settings.profile_names :fallback "Your player names (comma-separated)")
    (text profile.folder :placeholder "C:\\Users\\me\\Documents\\Go games" :label settings.profile_folder :fallback "Folder with your games")
    (command analysis.profile))
  ;; Keyboard shortcuts (user changes go to <config_dir>/keymap.kv).
  (section settings.keys :fallback Keys
    (keymap)
    (command keymap.reset))
  ;; Help -> Check for updates; GitHub releases.
  (section settings.updates :fallback Updates
    (bool updates.check :label settings.updates_check :fallback "Check for updates once a day")
    (choice updates.releases :columns 3 :label settings.updates_channel :fallback "Update to"
      (option auto "Automatic")
      (option stable "Stable releases")
      (option prerelease "Pre-releases"))
    (command help.check_updates)))

(form new_game :title command.file.new :fallback "New game"
  (section settings.board :fallback Board
    (choice new_game.size :columns 4 :label new_game.size :fallback "Board size"
      (option 9 "9 × 9")
      (option 13 "13 × 13")
      (option 19 "19 × 19")
      (option 25 "25 × 25"))
    (number new_game.size :step 1 :format "%.0f" :label new_game.custom_size :fallback "Custom size")
    (number new_game.handicap :step 1 :format "%.0f" :label new_game.handicap :fallback Handicap)
    (number new_game.komi :step 0.5 :format "%.1f" :label label.komi :fallback Komi)
    (choice rules :columns 3 :label label.rules :fallback Rules
      (option chinese Chinese)
      (option japanese Japanese)
      (option korean Korean)
      (option aga AGA)
      (option new-zealand "New Zealand")
      (option tromp-taylor Tromp-Taylor)))
  (section new_game.players :fallback Players
    (text new_game.black :placeholder Black :label label.black :fallback Black)
    (text new_game.white :placeholder White :label label.white :fallback White))
  (section new_game.opponent_section :fallback Opponent
    (choice new_game.opponent :columns 3 :label new_game.opponent :fallback "Engine plays"
      (option none "Nobody")
      (option white "White")
      (option black "Black"))
    ;; Which engine plays (KataGo, Leela...): the same setting as Settings -> AI play.
    (choice ai.engine :source opponents :when "new_game.opponent=white|new_game.opponent=black" :dropdown
      :label settings.opponent :fallback "AI opponent")
    ;; Human: KataGo's human network at the strength below. The others choose, among KataGo's
    ;; moves that lose at most a point, the one that fits the style (app/ai_style.h).
    (choice ai.style :when "ai.engine=" :columns 3 :label settings.ai_style :fallback "How it plays"
      (option strongest "Full strength")
      (option human "Human-like")
      (option territorial "Territorial")
      (option influence "Influence")
      (option fighting "Fighting")
      (option calm "Calm"))
    (choice ai.human_profile :when "ai.engine=,ai.style=human|ai.engine=katago-human|ai.engine=katago-human-cuda" :dropdown :label settings.ai_human_rank :fallback "Human-like: plays like"
      (option rank_20k 20k) (option rank_15k 15k) (option rank_10k 10k) (option rank_7k 7k) (option rank_5k 5k)
      (option rank_3k 3k) (option rank_1k 1k) (option rank_1d 1d) (option rank_3d 3d) (option rank_5d 5d)
      (option rank_7d 7d) (option rank_9d 9d) (option proyear_2023 "Pro 2023"))))

;; Game info: edits the SGF root (PB PW BR WR KM RE EV DT); Apply writes it back.
;; A Fox-style komi (375 = 3.75 zi) typed here is converted like on load.
(form game_info :title game_info.title :fallback "Game info"
  (section new_game.players :fallback Players
    (text game_info.black :placeholder Black :label label.black :fallback Black)
    (text game_info.black_rank :placeholder "e.g. 5d" :label game_info.black_rank :fallback "Black rank")
    (text game_info.white :placeholder White :label label.white :fallback White)
    (text game_info.white_rank :placeholder "e.g. 3k" :label game_info.white_rank :fallback "White rank"))
  (section game_info.game :fallback Game
    (number game_info.komi :step 0.5 :format "%.1f" :label label.komi :fallback Komi)
    (text game_info.result :placeholder "e.g. B+R, W+3.5" :label game_info.result :fallback Result)
    (text game_info.event :placeholder "" :label game_info.event :fallback Event)
    (text game_info.date :placeholder "YYYY-MM-DD" :label game_info.date :fallback Date)))

;; Komi only (Game > Komi…, or click the komi in the Game panel); same field as Game info.
(form komi :title komi.title :fallback "Komi"
  (section game_info.game :fallback Game
    (number game_info.komi :step 0.5 :format "%.1f" :label label.komi :fallback Komi)))
