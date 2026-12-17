#include "plugin.hpp"
#include <osdialog.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
static inline float sanitizef(float x) { return std::isfinite(x) ? x : 0.f; }

struct TropicStep : Module {
	static constexpr int PARTS = 8;
	static constexpr int MAX_STEPS = 64;
	static constexpr int BANKS = 4; // 0-2 presets, 3 custom

	enum ParamId {
		CLOCK_SOURCE_PARAM,
		BPM_PARAM,
		RUN_PARAM,
		RUN_SOURCE_PARAM,
		PATTERN_BANK_PARAM,
		PATTERN_PARAM,
		LENGTH_PARAM,
		VARIATION_MODE_PARAM,
		VARIATION_AMOUNT_PARAM,
		SWING_PARAM,
		EDIT_PART_PARAM,
		EDIT_STEP_PARAM,
		EDIT_STEP_ENABLED_PARAM,
		EDIT_CLOCK_DIV_PARAM,
		EDIT_RATCHET_PARAM,
		EDIT_BAR_PARAM,
		EDIT_STEP_GHOST_PARAM,
		ENUMS(MUTE_PARAM, PARTS),
		ENUMS(SOLO_PARAM, PARTS),
		ENUMS(ACCENT_PARAM, PARTS),
		ENUMS(PROBABILITY_PARAM, PARTS),
		ENUMS(STEP_BUTTON_PARAM, 16),
		PATTERN_LOCK_PARAM,
		PATTERN_SHIFT_PARAM,
		PATTERN_SHIFT_BARS_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT,
		RUN_INPUT,
		RESET_INPUT,
		PATTERN_BANK_CV_INPUT,
		PATTERN_CV_INPUT,
		ENUMS(ACCENT_CV_INPUT, PARTS),
		ENUMS(PROBABILITY_CV_INPUT, PARTS),
		GLOBAL_PROBABILITY_CV_INPUT,
		RATCHET_CV_INPUT,
		VARIATION_AMOUNT_CV_INPUT,
		LENGTH_CV_INPUT,
		SWING_CV_INPUT,
		RANDOMIZE_TRIGGER_INPUT,
		PATTERN_ADVANCE_TRIGGER_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		ENUMS(PART_OUTPUT, PARTS),
		CLOCK_OUTPUT,
		RESET_OUTPUT,
		END_OF_PATTERN_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		LIGHTS_LEN
	};

	struct PartPattern {
		std::array<bool, MAX_STEPS> step{};
		std::array<bool, MAX_STEPS> ghost{};
	};

	struct PatternData {
		std::string name;
		std::array<PartPattern, PARTS> part{};
	};

	std::array<std::vector<PatternData>, BANKS> banks;

	// Spoken pattern name while the underlying param stays the 0-15 index.
	struct PatternNameQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			auto* m = dynamic_cast<TropicStep*>(module);
			float v = getValue();
			int idx = std::isfinite(v) ? (int) std::round(v) : 0;
			if (!m)
				return string::f("Pattern %d", idx + 1);
			int bank = m->bankIndex();
			int p = m->patternIndex(bank);
			if (bank >= 0 && bank < BANKS && p >= 0 && p < (int) m->banks[bank].size())
				return m->banks[bank][p].name;
			return string::f("Pattern %d", p + 1);
		}
	};

	// Current editable/custom working patterns per bank slot (we keep custom bank editable)
	std::array<PartPattern, PARTS> customPattern{};
	std::string customSourceName = "Fresh custom pattern";
	std::array<PartPattern, PARTS> undoPatternSnapshot{};
	std::string undoSourceName = "Fresh custom pattern";
	bool hasUndoPatternSnapshot = false;
	std::array<PartPattern, PARTS> barClipboard{};
	bool hasBarClipboard = false;
	PartPattern partBarClipboard{};
	bool hasPartBarClipboard = false;
	bool stepClipboard = false;
	bool stepClipboardGhost = false;
	bool hasStepClipboard = false;

	dsp::SchmittTrigger clockTrigger;
	dsp::SchmittTrigger runButtonTrigger;
	dsp::SchmittTrigger resetTrigger;
	dsp::SchmittTrigger randomizeTrigger;
	dsp::SchmittTrigger patternAdvanceTrigger;
	dsp::PulseGenerator pulse[PARTS];

	bool running = true;
	int currentStep = 0;
	float phase = 0.f;
	// (no unused per-part pulse time state)
	uint32_t rng = 0x12345678u;

	int lastEditPart = -1;
	int lastEditStep = -1;
	int lastEditEnabled = -1;
	int lastEditGhost = -1;
	int lastEditBar = -1;
	int lastVarPart = -1;
	float lastVarAmount = -1.f;
	int lastBank = -1;
	int lastPattern = -1;
	int lastDivPart = -1;
	int lastRatPart = -1;
	int lastDivValue = -1;
	int lastRatValue = -1;
	std::array<int, 16> lastStepButtons{};
	bool suppressStepButtonApply = false;
	std::array<float, PARTS> partVariation{};
	std::array<int, PARTS> partClockDiv{}; // 1,2,4,8
	std::array<int, PARTS> partRatchet{};  // 1..4
	std::array<int, PARTS> partStepCounter{};
	dsp::PulseGenerator clockOutPulse;
	dsp::PulseGenerator resetOutPulse;
	dsp::PulseGenerator eopOutPulse;
	int ratchetRemaining[PARTS] = {};
	float ratchetTimer[PARTS] = {};
	float ratchetInterval[PARTS] = {};
	float ratchetVelocity[PARTS] = {};

	// Pattern Shift / Pattern Lock state
	int shiftBarCounter = 0;
	int patternAdvanceOffset = 0;
	int lockedBank = 0;
	int lockedPattern = 0;
	bool lockedValid = false;
	bool prevPatternLock = false;
	bool prevShiftOn = false;
	int prevShiftBars = 4;
	int heldLength = 16;
	float heldSwing = 0.f;


	// Spoken step position (Dec 2026): the stored value stays the global
	// step 1-64; the display speaks the step within its bar plus the bar
	// number, e.g. global 34 speaks as "2, Bar 3" ("Step 2 Bar 3" typed
	// entry is parsed back to the global value, as is a plain number).
	struct StepBarQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			int g = (int) std::round(getValue());
			g = g < 1 ? 1 : (g > 64 ? 64 : g);
			return string::f("%d, Bar %d", (g - 1) % 16 + 1, (g - 1) / 16 + 1);
		}
		void setDisplayValueString(std::string s) override {
			std::string low = s;
			for (char& c : low) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
			int nums[4]; int poss[4]; int n = 0;
			for (size_t i = 0; i < low.size() && n < 4;) {
				if (low[i] >= '0' && low[i] <= '9') {
					int v = 0; size_t start = i;
					while (i < low.size() && low[i] >= '0' && low[i] <= '9') { v = v * 10 + (low[i] - '0'); i++; }
					nums[n] = v; poss[n] = (int) start; n++;
				} else i++;
			}
			if (n == 0) return;
			int global;
			if (n >= 2) {
				size_t barPos = low.find("bar");
				int barIdx = -1;
				if (barPos != std::string::npos) {
					for (int i = 0; i < n; i++) if (poss[i] > (int) barPos) { barIdx = i; break; }
					if (barIdx < 0) barIdx = n - 1;
				} else barIdx = 1;
				int stepIdx = (barIdx == 0) ? 1 : 0;
				int bar = nums[barIdx] < 1 ? 1 : (nums[barIdx] > 4 ? 4 : nums[barIdx]);
				int step = nums[stepIdx] < 1 ? 1 : (nums[stepIdx] > 16 ? 16 : nums[stepIdx]);
				global = (bar - 1) * 16 + step;
			} else {
				global = nums[0] < 1 ? 1 : (nums[0] > 64 ? 64 : nums[0]);
			}
			setValue((float) global);
		}
	};

	TropicStep() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

		configSwitch(CLOCK_SOURCE_PARAM, 0.f, 1.f, 0.f, "Clock source", {"Internal", "External"});
		configParam(BPM_PARAM, 30.f, 300.f, 120.f, "BPM", " BPM");
		configButton(RUN_PARAM, "Run");
		configSwitch(RUN_SOURCE_PARAM, 0.f, 1.f, 0.f, "Run source", {"Internal", "External"});

		configSwitch(PATTERN_BANK_PARAM, 0.f, BANKS - 1, 0.f, "Pattern bank", {"Afro-Caribbean", "Latin", "Afro-6/8", "Custom"});
		getParamQuantity(PATTERN_BANK_PARAM)->snapEnabled = true;
		configParam<PatternNameQuantity>(PATTERN_PARAM, 0.f, 15.f, 0.f, "Pattern");
		getParamQuantity(PATTERN_PARAM)->snapEnabled = true;
		configParam(LENGTH_PARAM, 1.f, MAX_STEPS, 16.f, "Pattern length");
		getParamQuantity(LENGTH_PARAM)->snapEnabled = true;

		configSwitch(VARIATION_MODE_PARAM, 0.f, 3.f, 0.f, "Variation mode", {"Off", "Offset", "Multiply", "Offset + Multiply"});
		configParam(VARIATION_AMOUNT_PARAM, 0.f, 1.f, 0.f, "Selected part variation amount", "%", 0.f, 100.f);
		configParam(SWING_PARAM, 0.f, 0.6f, 0.f, "Swing", "%", 0.f, 100.f);

		configSwitch(PATTERN_LOCK_PARAM, 0.f, 1.f, 0.f, "Pattern Lock", {"Off", "On"});
		configSwitch(PATTERN_SHIFT_PARAM, 0.f, 1.f, 0.f, "Pattern Shift", {"Off", "On"});
		configParam(PATTERN_SHIFT_BARS_PARAM, 1.f, 64.f, 4.f, "Pattern Shift Bars", " bars");
		getParamQuantity(PATTERN_SHIFT_BARS_PARAM)->snapEnabled = true;
		getParamQuantity(PATTERN_SHIFT_BARS_PARAM)->randomizeEnabled = false;

		configParam(EDIT_PART_PARAM, 1.f, PARTS, 1.f, "Edit part");
		getParamQuantity(EDIT_PART_PARAM)->snapEnabled = true;
		configParam<StepBarQuantity>(EDIT_STEP_PARAM, 1.f, MAX_STEPS, 1.f, "Edit step");
		getParamQuantity(EDIT_STEP_PARAM)->snapEnabled = true;
		configSwitch(EDIT_STEP_ENABLED_PARAM, 0.f, 1.f, 0.f, "Selected step enabled", {"Off", "On"});
		configSwitch(EDIT_CLOCK_DIV_PARAM, 0.f, 3.f, 0.f, "Selected part clock division", {"1x", "1/2", "1/4", "1/8"});
		configSwitch(EDIT_RATCHET_PARAM, 0.f, 3.f, 0.f, "Selected part ratchet", {"1", "2", "3", "4"});
		configParam(EDIT_BAR_PARAM, 1.f, 4.f, 1.f, "Edit bar number");
		getParamQuantity(EDIT_BAR_PARAM)->snapEnabled = true;
		configSwitch(EDIT_STEP_GHOST_PARAM, 0.f, 1.f, 0.f, "Selected step ghost", {"Off", "On"});
		for (int i = 0; i < 16; i++) {
			configSwitch(STEP_BUTTON_PARAM + i, 0.f, 2.f, 0.f, string::f("Bar step %d", i + 1), {"Off", "On", "Ghost"});
		}

		for (int i = 0; i < PARTS; i++) {
			configSwitch(MUTE_PARAM + i, 0.f, 1.f, 1.f, string::f("Part %d mute", i + 1), {"Off", "On"});
			configSwitch(SOLO_PARAM + i, 0.f, 1.f, 0.f, string::f("Part %d solo", i + 1), {"Off", "On"});
			configParam(ACCENT_PARAM + i, 0.f, 1.f, 1.f, string::f("Part %d accent", i + 1), "%", 0.f, 100.f);
			configParam(PROBABILITY_PARAM + i, 0.f, 1.f, 1.f, string::f("Part %d hit probability", i + 1), "%", 0.f, 100.f);
			configOutput(PART_OUTPUT + i, string::f("Part %d trigger output", i + 1));
		}
		configOutput(CLOCK_OUTPUT, "Clock output");
		configOutput(RESET_OUTPUT, "Reset output");
		configOutput(END_OF_PATTERN_OUTPUT, "End of pattern output");

		configInput(CLOCK_INPUT, "Clock input");
		configInput(RUN_INPUT, "Run input");
		configInput(RESET_INPUT, "Reset input");
		configInput(PATTERN_BANK_CV_INPUT, "Pattern bank CV input");
		configInput(PATTERN_CV_INPUT, "Pattern CV input");
		for (int i = 0; i < PARTS; i++) {
			configInput(ACCENT_CV_INPUT + i, string::f("Part %d accent CV input", i + 1));
			configInput(PROBABILITY_CV_INPUT + i, string::f("Part %d hit probability CV input", i + 1));
		}
		configInput(GLOBAL_PROBABILITY_CV_INPUT, "Global probability CV input");
		configInput(RATCHET_CV_INPUT, "Ratchet CV input");
		configInput(VARIATION_AMOUNT_CV_INPUT, "Variation amount CV input");
		configInput(LENGTH_CV_INPUT, "Length CV input");
		configInput(SWING_CV_INPUT, "Swing CV input");
		configInput(RANDOMIZE_TRIGGER_INPUT, "Randomize selected part trigger input");
		configInput(PATTERN_ADVANCE_TRIGGER_INPUT, "Pattern advance (next pattern) trigger input");

		for (int i = 0; i < PARTS; i++) {
			partVariation[i] = 0.f;
			partClockDiv[i] = 1;
			partRatchet[i] = 1;
			partStepCounter[i] = 0;
		}
		rng ^= random::u32();
		if (rng == 0) rng = 0x12345678u;
		initBanks();
		resetPatternState();
		syncEditorFromCustom();
		syncVariationFromPart();
		syncDivRatchetFromPart();
	}

	void initBanks() {
		for (auto& b : banks) b.clear();

		auto add = [&](int bank, const std::string& name, const std::array<std::string, PARTS>& rows) {
			PatternData p; p.name = name;
			for (int part = 0; part < PARTS; part++) {
				for (int s = 0; s < MAX_STEPS; s++) {
					p.part[part].step[s] = false;
					p.part[part].ghost[s] = false;
				}
				const std::string& r = rows[part];
				for (int s = 0; s < (int)r.size() && s < MAX_STEPS; s++) {
					char c = r[s];
					p.part[part].step[s] = (c == 'x' || c == 'X' || c == '1');
					p.part[part].ghost[s] = (c == 'g' || c == 'G'); // optional ghost marker
					if (p.part[part].ghost[s]) p.part[part].step[s] = true;
				}
			}
			banks[bank].push_back(p);
		};

		// Bank 0: Afro-Caribbean foundations (32-step patterns: bar 2 varies bar 1)
		add(0, "Son Clave 2-3", {
			"x---x---x---x---x---x---x---x-x-x---x---x---x---x---xx-----x-x-x",
			"---x--x----x-------x--x----x-------x--x----x-------x--x---x-----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Son Clave 3-2", {
			"x--x---x--x-----x--x---x--x---x-x--x---x--x-----x--x---x-x---x--",
			"----x---x---x-------x---x---x-------x---x---x-----x-xx-----x---x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Rumba Clave 3-2", {
			"x---x--x---x----x---x--x---x--x-x---x--x---x----x---xx-x--x--x--",
			"---x----x----x-----x----x----x-----x----x----x----xx--------x--x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x--x----x-------x--x----x-------x--x----x-------xx-x---x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Bembe (12/8 feel)", {
			"x--x--x-x--x--x-x--x--x-x--x--x-x--x--x-x--x--x-x--x--x---x--x-x",
			"---x-----x---------x-----x---------x-----x--------xx----x-------",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-----x-----x---x-----x-----x---x-----x-----x---x-----x----x----",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"------x-------x-------x-------x-------x-------x---x---x------x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Shiko", {
			"x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--x--x--x--x--x---",
			"----x---x-----x-----x---x-----x-----x---x-----x---x-xx-------x-x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"-----x------x-------x------x---------x------x-----x-xx----x-----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Calypso Pulse", {
			"x---x-x-x---x-x-x---x-x-x---x-x-x---x-x-x---x-x-x---xxx----x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xx-x-x-x-",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Yoruba Talk", {
			"x--x---x--x--x--x--x---x--x---x-x--x---x--x--x--x--x---x-x---x--",
			"---x--x-----x------x--x-----x------x--x-----x------x--x----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-----x-----x---x-----x-----x---x-----x-----x---x-----x----x----",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"------x---x----------x---x------------x---x-------x--x--x-------",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(0, "Caribbean Road", {
			"x---x---x-x-x---x---x---x-x-x---x---x---x-x-x---x---xx---x-x---x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"--x---x---x---x---x---x---x-x-x---x---x---x---x---x---x--x-x-x--",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xx-x-x-x-",
			"----x---x---x-------x---x---x-------x---x---x-----x-xx-----x---x",
			"x---------------x---------------x---------------x-x-------------"
		});

		// Bank 1: Latin dance
		add(1, "Tresillo", {
			"x---x---x-------x---x---x---x---x---x---x-------x---xx-----x---x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"------x-------x-------x-------x-------x-------x---x---x------x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Cascara", {
			"x-x-x-xx-x-x-xx-x-x-x-xx-x-x-xx-x-x-x-xx-x-x-xx-x-x-xxxxx-x-xx--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Bossa Nova", {
			"x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--x--x--x--x--x---",
			"---x-----x-----x---x-----x-----x---x-----x-----x--xx----x-----x-",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Samba Basic", {
			"x---x---x---x---x---x---x---x---x---x---x---x---x---xx-----x---x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-----x-x-----x-x-----x-x-----x-x-----x-x-----x-x-----x------x-x",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xx-x-x-x-",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Cha-Cha", {
			"x---x---x--x----x---x---x--x--x-x---x---x--x----x---xx----x--x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Mambo Bell", {
			"x-x-x--x-x-x--x-x-x-x--x-x-x--x-x-x-x--x-x-x--x-x-x-xx-xx-x--x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Songo", {
			"x---x--x--x-----x---x--x--x---x-x---x--x--x-----x---xx-x-x---x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x---x---x-------x---x---x-------x---x---x-----x-xx-----x---x",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"------x-------x-------x-----x---------x-------x---x---x----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(1, "Guaguanco", {
			"x---x--x---x----x---x--x---x--x-x---x--x---x----x---xx-x--x--x--",
			"---x----x----x-----x----x----x-----x----x----x----xx--------x--x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x---x---x-------x-------x-------x---x---xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x--x----x-------x--x----x-x-----x--x----x-------xx-x---x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});

		add(1, "Cumbia Clasica", {
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x---x-x-x-",
			"----x-------x-------x-------x-------x-------x-------x-------x-xx",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-",
			"x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--",
			"x-------x---x---x-------x---x---x-------x---x---x-------x---x---",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x",
			"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx",
			"x-------x-------x-------x-------x-------x-------x-------x-----x-"
		});
		add(1, "Cumbia Sabanera", {
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x---x--x--",
			"----x---x---x-------x---x---x-------x---x---x-------x---x---x---",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-",
			"x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--",
			"------------x---------------x---------------x-------x---x---x-x-",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x",
			"x-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xx",
			"x-----x-x-----x-x-----x-x-----x-x-----x-x-----x-x-----x-x---x-x-"
		});
		add(1, "Cumbia Sonidera", {
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x---x-x---",
			"x---x---x---x---x---x---x---x---x---x---x---x---x---x---x---x-xx",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-",
			"x--x-x-x--x-x---x--x-x-x--x-x---x--x-x-x--x-x---x--x-x-x--x-x---",
			"--x---x---x---xx--x---x---x---xx--x---x---x---xx--x---x---x---xx",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x",
			"x-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xxx-xx",
			"x---x---x---x---x---x---x---x---x---x---x---x---x---x---x---x---"
		});

		// Bank 2: Afro/Caribbean dance
		add(2, "Reggaeton", {
			"x---x---x---x---x---x---x---x---x---x---x---x---x---xx-----x---x",
			"---x--x----x--x----x--x----x--x----x--x----x--x----x--x---x--x--",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Dancehall", {
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"------x-------x-------x-------x-------x-------x---x---x------x--",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---x---x---x---x---x---x---x---x---x---x---x---x---xx-----x---x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x---x---x-------x-------x-----x-xx-----x---x",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Soca", {
			"x---x---x---x---x---x---x---x---x---x---x---x---x---xx-----x---x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xx-x-x-x-",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Afro 6-8 Bell", {
			"x--x--x-x--x--x-x--x--x-x--x--x-x--x--x-x--x--x-x--x--x---x--x-x",
			"------x-------x-------x-------x-------x-------x---x---x------x--",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"---x------x--------x------x--------x------x-------xx-----x------",
			"x-----------x---x-----------x---x-----------x---x-x--------x----",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"-----x--------x-------x--------x-",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Highlife", {
			"x--x---x--x---x-x--x---x--x---x-x--x---x--x---x-x--x---x-x---x--",
			"----x--x----x--x----x--x----x--x----x--x----x--x----xx-x---x--x-",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"------x-------x-------x-------x-------x-------x---x---x------x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Kompa", {
			"x---x---x---x---x---x---x---x---x---x---x---x---x---xx-----x---x",
			"----x--x----x--x----x--x----x--x----x--x----x--x----xx-x---x--x-",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xx-x-x-x-",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Zouk Bounce", {
			"x---x-x---x-x---x---x-x---x-x---x---x-x---x-x---x---xxx--x-x----",
			"----x---x---x-------x---x---x-------x---x---x-----x-xx-----x---x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"x-------x-------x-------x-------x-------x-------x-x------------x",
			"-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xx-x-x-x-",
			"----x-------x-------x-------x-x-----x-------x-----x-xx-----x-x--",
			"x---------------x---------------x---------------x-x-------------"
		});
		add(2, "Gahu Drive", {
			"x--x--x---x--x--x--x--x---x--x--x--x--x---x--x--x--x--x--x--x---",
			"---x----x-----x----x----x-----x----x----x-----x---xx---------x-x",
			"x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-x-xxx--x-x-x-x",
			"----x-------x-------x-------x-------x-------x-----x-xx-----x----",
			"x-----x-----x---x-----x-----x---x-----x-----x---x-----x----x----",
			"--x---x---x---x---x---x---x---x---x---x---x---x---x---x--x---x--",
			"------x-------x-------x-----x---------x-------x---x---x----x----",
			"x---------------x---------------x---------------x-x-------------"
		});

		// Bank 3: Custom (one editable pattern for v1)
		banks[3].clear();
		PatternData custom;
		custom.name = "Custom 1";
		for (int part = 0; part < PARTS; part++) {
			for (int s = 0; s < MAX_STEPS; s++) {
				custom.part[part].step[s] = false;
				custom.part[part].ghost[s] = false;
			}
		}
		banks[3].push_back(custom);
		customPattern = banks[3][0].part;
	}

	void resetPatternState() {
		currentStep = 0;
		phase = 0.f;
		for (int i = 0; i < PARTS; i++) {
			partStepCounter[i] = 0;
			ratchetRemaining[i] = 0;
			ratchetTimer[i] = 0.f;
			ratchetInterval[i] = 0.f;
			ratchetVelocity[i] = 0.f;
		}
		resetOutPulse.trigger(0.001f);
	}

	int editPartIndex() {
		return clamp((int)std::round(params[EDIT_PART_PARAM].getValue()) - 1, 0, PARTS - 1);
	}
	int editStepIndex() {
		int maxStep = clamp((int)std::round(params[LENGTH_PARAM].getValue()), 1, MAX_STEPS);
		return clamp((int)std::round(params[EDIT_STEP_PARAM].getValue()) - 1, 0, maxStep - 1);
	}
	void saveUndoPatternSnapshot() {
		undoPatternSnapshot = customPattern;
		undoSourceName = customSourceName;
		hasUndoPatternSnapshot = true;
	}

	bool restoreUndoPatternSnapshot() {
		if (isPatternLocked()) return false;
		if (!hasUndoPatternSnapshot) return false;
		customPattern = undoPatternSnapshot;
		customSourceName = undoSourceName;
		params[PATTERN_BANK_PARAM].setValue(3.f);
		params[PATTERN_PARAM].setValue(0.f);
		hasUndoPatternSnapshot = false; // one-level undo
		syncEditorFromCustom();
		return true;
	}

	void syncStepButtonsFromPattern() {
		int p = editPartIndex();
		int bar = editBarIndex();
		int start = bar * 16;
		int bank = bankIndex();
		int pat = patternIndex(bank);
		suppressStepButtonApply = true;
		for (int i = 0; i < 16; i++) {
			int step = start + i;
			int v = 0;
			bool gh = getBaseGhost(bank, pat, p, step);
			bool en = getBaseStep(bank, pat, p, step);
			if (gh) v = 2;
			else if (en) v = 1;
			params[STEP_BUTTON_PARAM + i].setValue((float)v);
			lastStepButtons[i] = v;
			if (paramQuantities[STEP_BUTTON_PARAM + i])
				paramQuantities[STEP_BUTTON_PARAM + i]->name = string::f("Part %d bar %d step %d", p + 1, bar + 1, i + 1);
		}
		suppressStepButtonApply = false;
	}

	bool editorSynced() const {
		return lastBank != -1 && lastPattern != -1 && lastEditPart != -1 && lastEditStep != -1 && lastEditBar != -1 && lastEditEnabled != -1 && lastEditGhost != -1;
	}

	void syncEditorFromCustom() {
		int p = editPartIndex();
		int s = editStepIndex();
		int bank = bankIndex();
		int pat = patternIndex(bank);
		bool enb = getBaseStep(bank, pat, p, s);
		bool ghb = getBaseGhost(bank, pat, p, s);
		int en = enb ? 1 : 0;
		int gh = ghb ? 1 : 0;
		params[EDIT_STEP_ENABLED_PARAM].setValue(en ? 1.f : 0.f);
		params[EDIT_STEP_GHOST_PARAM].setValue(gh ? 1.f : 0.f);
		lastEditPart = p;
		lastEditStep = s;
		lastEditBar = s / 16;
		lastEditEnabled = en;
		lastEditGhost = gh;
		lastBank = bank;
		lastPattern = pat;
		syncStepButtonsFromPattern();
	}
	void syncVariationFromPart() {
		int p = editPartIndex();
		float amt = clampf(partVariation[p], 0.f, 1.f);
		params[VARIATION_AMOUNT_PARAM].setValue(amt);
		lastVarPart = p;
		lastVarAmount = amt;
	}
	static int clockDivFromParam(int v) {
		switch (clamp(v, 0, 3)) {
			case 0: return 1;
			case 1: return 2;
			case 2: return 4;
			case 3: return 8;
			default: return 1;
		}
	}
	static int clockDivToParam(int div) {
		if (div <= 1) return 0;
		if (div == 2) return 1;
		if (div == 4) return 2;
		return 3;
	}
	void syncDivRatchetFromPart() {
		int p = editPartIndex();
		int divParam = clockDivToParam(partClockDiv[p]);
		int ratParam = clamp(partRatchet[p] - 1, 0, 3);
		params[EDIT_CLOCK_DIV_PARAM].setValue((float)divParam);
		params[EDIT_RATCHET_PARAM].setValue((float)ratParam);
		lastDivPart = p;
		lastRatPart = p;
		lastDivValue = divParam;
		lastRatValue = ratParam;
	}
	int editBarIndex() {
		return clamp((int)std::round(params[EDIT_BAR_PARAM].getValue()) - 1, 0, 3);
	}

	void applyStepButtonsToCustom() {
		if (suppressStepButtonApply) return;
		if (!editorSynced()) {
			syncEditorFromCustom();
			return;
		}
		if (isPatternLocked()) {
			// Re-sync only if a button was actually moved while locked.
			int p = editPartIndex();
			int bar = editBarIndex();
			int bank = bankIndex();
			int pat = patternIndex(bank);
			bool differs = false;
			for (int i = 0; i < 16; i++) {
				int v = clamp((int)std::round(sanitizef(params[STEP_BUTTON_PARAM + i].getValue())), 0, 2);
				int cur = getBaseGhost(bank, pat, p, bar * 16 + i) ? 2 : (getBaseStep(bank, pat, p, bar * 16 + i) ? 1 : 0);
				if (v != cur) {
					differs = true;
					break;
				}
			}
			if (differs)
				syncStepButtonsFromPattern();
			return;
		}
		int p = editPartIndex();
		int bar = editBarIndex();
		int start = bar * 16;
		for (int i = 0; i < 16; i++) {
			int v = (int)std::round(params[STEP_BUTTON_PARAM + i].getValue());
			v = clamp(v, 0, 2);
			if (v == lastStepButtons[i]) continue;
			// Only treat as a real edit when synced (guard above).
			int bank = bankIndex();
			int pat = patternIndex(bank);
			saveUndoPatternSnapshot();
			if (bank != 3) {
				customSourceName = sourceLabelForBankPattern(bank, pat);
				for (int part = 0; part < PARTS; part++) {
					for (int step = 0; step < MAX_STEPS; step++) {
						customPattern[part].step[step] = getBaseStep(bank, pat, part, step);
						customPattern[part].ghost[step] = getBaseGhost(bank, pat, part, step);
					}
				}
				params[PATTERN_BANK_PARAM].setValue(3.f);
				params[PATTERN_PARAM].setValue(0.f);
			}
			int step = start + i;
			customPattern[p].step[step] = (v >= 1);
			customPattern[p].ghost[step] = (v == 2);
			lastStepButtons[i] = v;
			// Follow the edited step so detail controls point to it.
			params[EDIT_STEP_PARAM].setValue((float)(step + 1));
			lastEditPart = p;
			lastEditStep = step;
			lastEditEnabled = customPattern[p].step[step] ? 1 : 0;
			lastEditGhost = customPattern[p].ghost[step] ? 1 : 0;
			lastEditBar = bar;
			lastBank = bankIndex();
			lastPattern = patternIndex(lastBank);
			params[EDIT_STEP_ENABLED_PARAM].setValue(lastEditEnabled ? 1.f : 0.f);
			params[EDIT_STEP_GHOST_PARAM].setValue(lastEditGhost ? 1.f : 0.f);
			return;
		}
	}

	void applyEditorToCustom() {
		applyStepButtonsToCustom();
		int p = editPartIndex();
		int s = editStepIndex();
		int en = params[EDIT_STEP_ENABLED_PARAM].getValue() > 0.5f ? 1 : 0;
		int gh = params[EDIT_STEP_GHOST_PARAM].getValue() > 0.5f ? 1 : 0;
		int bar = editBarIndex();
		int bank = bankIndex();
		int pat = patternIndex(bank);
		if (!editorSynced()) {
			syncEditorFromCustom();
			return;
		}
		if (bank != lastBank || pat != lastPattern) {
			syncEditorFromCustom();
			return;
		}

		if (bar != lastEditBar) {
			int barStart = bar * 16;
			int lengthNow = clamp((int)std::round(params[LENGTH_PARAM].getValue()), 1, MAX_STEPS);
			int target = clamp(barStart, 0, lengthNow - 1);
			params[EDIT_STEP_PARAM].setValue((float)(target + 1));
			lastEditBar = bar;
			s = editStepIndex();
			syncEditorFromCustom();
			syncVariationFromPart();
			syncDivRatchetFromPart();
			return;
		}

		bool changedPartOrStep = (p != lastEditPart || s != lastEditStep);
		if (changedPartOrStep) {
			// keep bar in sync with step
			lastEditBar = s / 16;
			params[EDIT_BAR_PARAM].setValue((float)(lastEditBar + 1));
			syncEditorFromCustom();
			syncVariationFromPart();
			syncDivRatchetFromPart();
			return;
		}

		if (en != lastEditEnabled || gh != lastEditGhost) {
			if (isPatternLocked()) {
				// Pattern fields are frozen while locked; re-sync the
				// editor to the locked pattern and fall through so the
				// per-part performance fields below remain live.
				syncEditorFromCustom();
			} else {
			int bank = bankIndex();
			int pat = patternIndex(bank);
			saveUndoPatternSnapshot();
			if (bank != 3) {
				// Copy current preset into custom first so editing doesn't wipe the rest.
				customSourceName = sourceLabelForBankPattern(bank, pat);
				for (int part = 0; part < PARTS; part++) {
					for (int step = 0; step < MAX_STEPS; step++) {
						customPattern[part].step[step] = getBaseStep(bank, pat, part, step);
						customPattern[part].ghost[step] = getBaseGhost(bank, pat, part, step);
					}
				}
			}
			customPattern[p].step[s] = (en == 1);
			customPattern[p].ghost[s] = (gh == 1);
			if (gh == 1 && en == 0) {
				customPattern[p].step[s] = true; // ghost implies a hit
				params[EDIT_STEP_ENABLED_PARAM].setValue(1.f);
				en = 1;
			}
			// editing custom pattern implies custom bank selection
			params[PATTERN_BANK_PARAM].setValue(3.f);
			params[PATTERN_PARAM].setValue(0.f);
			lastEditEnabled = en;
			lastEditGhost = gh;
			lastBank = 3;
			lastPattern = 0;
			syncStepButtonsFromPattern();
			}
		}

		float amt = clampf(params[VARIATION_AMOUNT_PARAM].getValue(), 0.f, 1.f);
		if (p != lastVarPart) {
			syncVariationFromPart();
		} else if (std::fabs(amt - lastVarAmount) > 0.0001f) {
			partVariation[p] = amt;
			lastVarAmount = amt;
		}

		int divParam = (int)std::round(params[EDIT_CLOCK_DIV_PARAM].getValue());
		if (p != lastDivPart) {
			syncDivRatchetFromPart();
		} else if (divParam != lastDivValue) {
			partClockDiv[p] = clockDivFromParam(divParam);
			lastDivValue = divParam;
		}

		int ratParam = (int)std::round(params[EDIT_RATCHET_PARAM].getValue());
		if (p != lastRatPart) {
			syncDivRatchetFromPart();
		} else if (ratParam != lastRatValue) {
			partRatchet[p] = clamp(ratParam + 1, 1, 4);
			lastRatValue = ratParam;
		}
	}

	bool isPatternLocked() {
		return params[PATTERN_LOCK_PARAM].getValue() > 0.5f;
	}

	std::string bankName(int bank) const {
		static const char* names[BANKS] = {"Afro-Caribbean", "Latin", "African-Caribbean", "Custom"};
		int b = clamp(bank, 0, BANKS - 1);
		return names[b];
	}

	std::string patternName(int bank, int pat) const {
		int b = clamp(bank, 0, BANKS - 1);
		if (banks[b].empty()) return "Pattern 1";
		int p = clamp(pat, 0, (int)banks[b].size() - 1);
		if (banks[b][p].name.empty()) return string::f("Pattern %d", p + 1);
		return banks[b][p].name;
	}

	std::string sourceLabelForBankPattern(int bank, int pat) const {
		int b = clamp(bank, 0, BANKS - 1);
		if (b == 3) return "Fresh custom pattern";
		return "Derived from " + bankName(b) + " — " + patternName(b, pat);
	}

	int rawBankIndex() {
		int b = (int)std::round(sanitizef(params[PATTERN_BANK_PARAM].getValue()));
		if (inputs[PATTERN_BANK_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[PATTERN_BANK_CV_INPUT].getVoltage()) / 10.f, 0.f, 1.f);
			b = (int)std::floor(v * BANKS);
		}
		return clamp(b, 0, BANKS - 1);
	}

	int rawPatternIndex(int bank) {
		int count = std::max(1, (int)banks[clamp(bank, 0, BANKS - 1)].size());
		int p = (int)std::round(sanitizef(params[PATTERN_PARAM].getValue()));
		if (inputs[PATTERN_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[PATTERN_CV_INPUT].getVoltage()) / 10.f, 0.f, 1.f);
			p = (int)std::floor(v * count);
		}
		if (p >= count) p = count - 1;
		return clamp(p, 0, count - 1);
	}

	void captureLockedSelection() {
		lockedBank = rawBankIndex();
		lockedPattern = rawPatternIndex(lockedBank);
		lockedValid = true;
	}

	int bankIndex() {
		if (isPatternLocked()) {
			if (!lockedValid)
				captureLockedSelection();
			return clamp(lockedBank, 0, BANKS - 1);
		}
		return rawBankIndex();
	}

	int patternIndex(int bank) {
		if (isPatternLocked()) {
			if (!lockedValid)
				captureLockedSelection();
			int lockedB = clamp(lockedBank, 0, BANKS - 1);
			int count = std::max(1, (int)banks[lockedB].size());
			return clamp(lockedPattern, 0, count - 1);
		}
		int count = std::max(1, (int)banks[clamp(bank, 0, BANKS - 1)].size());
		int p = rawPatternIndex(bank);
		int off = ((patternAdvanceOffset % count) + count) % count;
		return (p + off) % count;
	}

	int computeEffectiveLength() {
		int base = (int)std::round(sanitizef(params[LENGTH_PARAM].getValue()));
		if (inputs[LENGTH_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[LENGTH_CV_INPUT].getVoltage()) / 10.f, -1.f, 1.f);
			base += (int)std::round(v * 63.f);
		}
		return clamp(base, 1, MAX_STEPS);
	}

	float computeEffectiveSwing() {
		float swing = clampf(sanitizef(params[SWING_PARAM].getValue()), 0.f, 0.6f);
		if (inputs[SWING_CV_INPUT].isConnected()) {
			float v = clampf(sanitizef(inputs[SWING_CV_INPUT].getVoltage()) / 10.f, -1.f, 1.f);
			swing = clampf(swing + v * 0.6f, 0.f, 0.6f);
		}
		return swing;
	}

	float getVariationAmountCvOffset() {
		if (!inputs[VARIATION_AMOUNT_CV_INPUT].isConnected())
			return 0.f;
		return clampf(sanitizef(inputs[VARIATION_AMOUNT_CV_INPUT].getVoltage()) / 10.f, -1.f, 1.f);
	}

	void randomizeSelectedPart() {
		if (isPatternLocked())
			return;
		saveUndoPatternSnapshot();
		int p = editPartIndex();
		for (int s = 0; s < MAX_STEPS; s++) {
			customPattern[p].step[s] = (rand01() < 0.25f);
			customPattern[p].ghost[s] = false;
		}
		params[PATTERN_BANK_PARAM].setValue(3.f);
		params[PATTERN_PARAM].setValue(0.f);
		syncEditorFromCustom();
	}

	void createShiftedPattern() {
		if (isPatternLocked())
			return;
		saveUndoPatternSnapshot();
		for (int part = 0; part < PARTS; part++) {
			for (int s = 0; s < MAX_STEPS; s++) {
				customPattern[part].step[s] = (rand01() < 0.25f);
				customPattern[part].ghost[s] = false;
			}
		}
		params[PATTERN_BANK_PARAM].setValue(3.f);
		params[PATTERN_PARAM].setValue(0.f);
		syncEditorFromCustom();
	}

	bool getBaseStep(int bank, int pat, int part, int step) const {
		if (bank == 3) return customPattern[part].step[clamp(step, 0, MAX_STEPS - 1)];
		int b = clamp(bank, 0, BANKS - 1);
		if (banks[b].empty()) return false;
		int pIndex = clamp(pat, 0, (int)banks[b].size() - 1);
		const auto& ptn = banks[b][pIndex];
		int sidx = clamp(step, 0, MAX_STEPS - 1);
		return ptn.part[part].step[sidx];
	}
	bool getBaseGhost(int bank, int pat, int part, int step) const {
		if (bank == 3) return customPattern[part].ghost[clamp(step, 0, MAX_STEPS - 1)];
		int b = clamp(bank, 0, BANKS - 1);
		if (banks[b].empty()) return false;
		int pIndex = clamp(pat, 0, (int)banks[b].size() - 1);
		const auto& ptn = banks[b][pIndex];
		int sidx = clamp(step, 0, MAX_STEPS - 1);
		return ptn.part[part].ghost[sidx];
	}

	float rand01() {
		// simple LCG
		rng = rng * 1664525u + 1013904223u;
		return (float)(rng & 0x00FFFFFFu) / (float)0x01000000u;
	}

	static bool euclideanHit(int step, int pulses, int length) {
		if (length <= 0) return false;
		pulses = clamp(pulses, 0, length);
		if (pulses <= 0) return false;
		if (pulses >= length) return true;
		// Bresenham-style euclidean distribution
		return ((step * pulses) % length) < pulses;
	}

	bool stepActive(int bank, int pat, int part, int step, int length, bool* isGhost = nullptr) {
		int mode = (int)std::round(params[VARIATION_MODE_PARAM].getValue());
		float amt = clampf(partVariation[part] + getVariationAmountCvOffset(), 0.f, 1.f);
		int srcStep = step;

		if (mode == 1 || mode == 3) {
			// Offset (Zularic-like): rotate pattern by amount, with part-specific offsets.
			int maxOffset = std::max(1, length / 2);
			float partFactor = 0.35f + 0.1f * (float)(part % 4); // small per-part difference
			int offset = (int)std::round(amt * maxOffset * partFactor);
			if (part % 2 == 1) offset = -offset;
			srcStep = (step - offset) % length;
			if (srcStep < 0) srcStep += length;
		}

		bool hit = getBaseStep(bank, pat, part, srcStep);
		bool ghost = getBaseGhost(bank, pat, part, srcStep);

		if (mode == 2 || mode == 3) {
			// Multiply/fill (Numeric-like): blend base pattern with an euclidean layer.
			int basePulses = 0;
			for (int i = 0; i < length; i++) if (getBaseStep(bank, pat, part, i)) basePulses++;
			if (basePulses <= 0) basePulses = 1;
			int extra = (int)std::round(amt * std::max(1, length / 4));
			int pulses = clamp(basePulses + (part % 2 == 0 ? extra : extra / 2), 1, length);
			bool euc = euclideanHit((step + part) % length, pulses, length);
			if (amt < 0.001f) {
				// no change
			} else if (amt < 0.5f) {
				// mostly preserve base, lightly add
				bool add = (euc && ((step + part) % 3 == 0));
				if (!hit && add) { hit = true; ghost = false; }
			} else {
				// stronger blend
				if (!hit && euc) { hit = true; ghost = false; }
			}
		}

		if (isGhost) *isGhost = hit && ghost;
		return hit;
	}

	bool shouldRun() {
		bool runSourceExternal = params[RUN_SOURCE_PARAM].getValue() > 0.5f;
		if (runSourceExternal) {
			// Run input gates running when high
			return inputs[RUN_INPUT].getVoltage() >= 1.f;
		}
		return running;
	}

	void advanceStep() {
		// Pattern Shift counter: counts fired steps only while Shift is
		// On and unlocked. On reaching Bars x 16 steps, create a new
		// pattern and hear it from the current step onward.
		{
			bool shiftOn = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
			bool locked = isPatternLocked();
			if (shiftOn && !locked) {
				shiftBarCounter++;
				int bars = clamp((int)std::round(sanitizef(params[PATTERN_SHIFT_BARS_PARAM].getValue())), 1, 64);
				if (shiftBarCounter >= bars * 16) {
					shiftBarCounter = 0;
					createShiftedPattern();
				}
			}
		}

		heldLength = computeEffectiveLength();
		if (currentStep >= heldLength)
			currentStep = 0;
		int bank = bankIndex();
		int pat = patternIndex(bank);
		int length = heldLength;

		float globalProbMul = 1.f;
		if (inputs[GLOBAL_PROBABILITY_CV_INPUT].isConnected())
			globalProbMul = clampf(sanitizef(inputs[GLOBAL_PROBABILITY_CV_INPUT].getVoltage()) / 10.f, 0.f, 1.f);

		// determine if any solo active
		bool anySolo = false;
		for (int i = 0; i < PARTS; i++) if (params[SOLO_PARAM + i].getValue() > 0.5f) { anySolo = true; break; }

		for (int part = 0; part < PARTS; part++) {
			bool muted = params[MUTE_PARAM + part].getValue() > 0.5f;
			bool solo = params[SOLO_PARAM + part].getValue() > 0.5f;
			bool allowed = !muted && (!anySolo || solo);

			int div = clamp(partClockDiv[part], 1, 8);
			bool divHit = (partStepCounter[part] % div) == 0;
			partStepCounter[part]++;

			if (!allowed || !divHit) continue;

			bool isGhost = false;
			if (stepActive(bank, pat, part, currentStep, length, &isGhost)) {
				float prob = sanitizef(params[PROBABILITY_PARAM + part].getValue());
				if (inputs[PROBABILITY_CV_INPUT + part].isConnected()) prob += sanitizef(inputs[PROBABILITY_CV_INPUT + part].getVoltage()) / 10.f;
				prob = clampf(prob, 0.f, 1.f) * globalProbMul;
				if (rand01() <= prob) {
					float accent = params[ACCENT_PARAM + part].getValue();
					if (inputs[ACCENT_CV_INPUT + part].isConnected()) accent += inputs[ACCENT_CV_INPUT + part].getVoltage() / 10.f;
					accent = clampf(accent, 0.f, 1.f);
					if (isGhost) accent *= 0.35f; // ghost note = lower accent
					int rat = clamp(partRatchet[part], 1, 4);
					if (inputs[RATCHET_CV_INPUT].isConnected())
						rat = clamp(rat + (int)std::round(sanitizef(inputs[RATCHET_CV_INPUT].getVoltage())), 1, 4);
					ratchetRemaining[part] = rat;
					ratchetTimer[part] = 0.f; // fire immediately in process
					ratchetInterval[part] = 0.06f / (float)rat; // short burst within step
					ratchetVelocity[part] = 5.f + 5.f * accent;
				}
			}
		}

		clockOutPulse.trigger(0.001f);
		currentStep++;
		if (currentStep >= length) {
			currentStep = 0;
			eopOutPulse.trigger(0.001f);
		}
		// Sample swing for the next step boundary.
		heldSwing = computeEffectiveSwing();
	}

	void process(const ProcessArgs& args) override {
		// Pattern Lock capture edge, Pattern Shift enable edge, and
		// Pattern Shift Bars changes all take effect before editing and
		// playback decisions this block.
		{
			bool lockNow = isPatternLocked();
			if (lockNow && !prevPatternLock)
				captureLockedSelection();
			if (!lockNow)
				lockedValid = false;
			prevPatternLock = lockNow;

			bool shiftNow = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
			if (shiftNow && !prevShiftOn)
				shiftBarCounter = 0;
			prevShiftOn = shiftNow;

			int barsNow = clamp((int)std::round(sanitizef(params[PATTERN_SHIFT_BARS_PARAM].getValue())), 1, 64);
			if (barsNow != prevShiftBars) {
				shiftBarCounter = 0;
				prevShiftBars = barsNow;
			}
		}

		applyEditorToCustom();

		// Run button toggles internal run state
		if (runButtonTrigger.process(params[RUN_PARAM].getValue() > 0.5f)) {
			running = !running;
		}

		// Reset
		bool doReset = resetTrigger.process(sanitizef(inputs[RESET_INPUT].getVoltage()));
		if (doReset) {
			resetPatternState();
		}

		// Randomize and Pattern Advance triggers, before clock advance so
		// an aligned gate affects the step it arrives with. Both are
		// consumed and blocked while Pattern Lock is on.
		if (randomizeTrigger.process(sanitizef(inputs[RANDOMIZE_TRIGGER_INPUT].getVoltage()))) {
			if (!isPatternLocked())
				randomizeSelectedPart();
		}
		if (patternAdvanceTrigger.process(sanitizef(inputs[PATTERN_ADVANCE_TRIGGER_INPUT].getVoltage()))) {
			if (!isPatternLocked()) {
				patternAdvanceOffset++;
				if (patternAdvanceOffset > 1000000)
					patternAdvanceOffset = 0;
			}
		}

		bool extClock = params[CLOCK_SOURCE_PARAM].getValue() > 0.5f;
		bool runNow = shouldRun();
		if (currentStep >= heldLength) currentStep = 0;

		if (extClock) {
			bool clockEdge = clockTrigger.process(inputs[CLOCK_INPUT].getVoltage());
			if (clockEdge && runNow) {
				advanceStep();
			}
		} else {
			if (runNow) {
				float bpm = clampf(params[BPM_PARAM].getValue(), 30.f, 300.f);
				float hz = bpm / 60.f * 4.f; // 16th-note base clock
				phase += hz * args.sampleTime;
				float swing = heldSwing;
				// Simple swing: delay every other 16th step.
				float threshold = ((currentStep % 2) == 1) ? (1.f + swing) : 1.f;
				if (threshold < 0.1f) threshold = 0.1f;
				while (phase >= threshold) {
					phase -= threshold;
					advanceStep();
					// Recompute for next step in case length/step changed.
					threshold = ((currentStep % 2) == 1) ? (1.f + swing) : 1.f;
					if (threshold < 0.1f) threshold = 0.1f;
				}
			}
		}

		// Ratchet scheduler
		for (int i = 0; i < PARTS; i++) {
			if (ratchetRemaining[i] > 0) {
				ratchetTimer[i] -= args.sampleTime;
				if (ratchetTimer[i] <= 0.f) {
					pulse[i].trigger(0.004f + 0.002f * ratchetVelocity[i] * 0.1f);
					ratchetRemaining[i]--;
					ratchetTimer[i] = ratchetInterval[i];
				}
			}
			bool gate = pulse[i].process(args.sampleTime);
			outputs[PART_OUTPUT + i].setVoltage(gate ? 10.f : 0.f);
		}

		outputs[CLOCK_OUTPUT].setVoltage(clockOutPulse.process(args.sampleTime) ? 10.f : 0.f);
		outputs[RESET_OUTPUT].setVoltage(resetOutPulse.process(args.sampleTime) ? 10.f : 0.f);
		outputs[END_OF_PATTERN_OUTPUT].setVoltage(eopOutPulse.process(args.sampleTime) ? 10.f : 0.f);
	}

	json_t* dataToJson() override {
		applyEditorToCustom();
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "running", json_boolean(running));
		json_object_set_new(rootJ, "currentStep", json_integer(currentStep));
		json_t* customJ = json_array();
		for (int p = 0; p < PARTS; p++) {
			json_t* row = json_array();
			for (int s = 0; s < MAX_STEPS; s++) json_array_append_new(row, json_boolean(customPattern[p].step[s]));
			json_array_append_new(customJ, row);
		}
		json_object_set_new(rootJ, "customPattern", customJ);
		json_t* ghostJ = json_array();
		for (int p = 0; p < PARTS; p++) {
			json_t* row = json_array();
			for (int s = 0; s < MAX_STEPS; s++) json_array_append_new(row, json_boolean(customPattern[p].ghost[s]));
			json_array_append_new(ghostJ, row);
		}
		json_object_set_new(rootJ, "customPatternGhost", ghostJ);
		json_object_set_new(rootJ, "customSourceName", json_string(customSourceName.c_str()));
		json_t* varJ = json_array();
		for (int i = 0; i < PARTS; i++) json_array_append_new(varJ, json_real(partVariation[i]));
		json_object_set_new(rootJ, "partVariation", varJ);
		json_t* divJ = json_array();
		json_t* ratJ = json_array();
		for (int i = 0; i < PARTS; i++) {
			json_array_append_new(divJ, json_integer(partClockDiv[i]));
			json_array_append_new(ratJ, json_integer(partRatchet[i]));
		}
		json_object_set_new(rootJ, "partClockDiv", divJ);
		json_object_set_new(rootJ, "partRatchet", ratJ);
		json_object_set_new(rootJ, "shiftBarCounter", json_integer(shiftBarCounter));
		json_object_set_new(rootJ, "patternAdvanceOffset", json_integer(patternAdvanceOffset));
		json_object_set_new(rootJ, "lockedBank", json_integer(lockedBank));
		json_object_set_new(rootJ, "lockedPattern", json_integer(lockedPattern));
		json_object_set_new(rootJ, "lockedValid", json_boolean(lockedValid));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		if (!rootJ) return;
		json_t* r = json_object_get(rootJ, "running");
		if (r) running = json_boolean_value(r);
		json_t* csn = json_object_get(rootJ, "customSourceName");
		if (csn && json_is_string(csn)) customSourceName = json_string_value(csn);
		else customSourceName = "Fresh custom pattern";
		json_t* cs = json_object_get(rootJ, "currentStep");
		if (cs) currentStep = clamp((int)json_integer_value(cs), 0, MAX_STEPS - 1);
		json_t* customJ = json_object_get(rootJ, "customPattern");
		if (customJ && json_is_array(customJ)) {
			for (int p = 0; p < PARTS && p < (int)json_array_size(customJ); p++) {
				json_t* row = json_array_get(customJ, p);
				if (!row || !json_is_array(row)) continue;
				for (int s = 0; s < MAX_STEPS && s < (int)json_array_size(row); s++) {
					json_t* v = json_array_get(row, s);
					customPattern[p].step[s] = v ? json_boolean_value(v) : false;
					customPattern[p].ghost[s] = false;
				}
			}
		}
		json_t* ghostJ = json_object_get(rootJ, "customPatternGhost");
		if (ghostJ && json_is_array(ghostJ)) {
			for (int p = 0; p < PARTS && p < (int)json_array_size(ghostJ); p++) {
				json_t* row = json_array_get(ghostJ, p);
				if (!row || !json_is_array(row)) continue;
				for (int s = 0; s < MAX_STEPS && s < (int)json_array_size(row); s++) {
					json_t* v = json_array_get(row, s);
					customPattern[p].ghost[s] = v ? json_boolean_value(v) : false;
					if (customPattern[p].ghost[s]) customPattern[p].step[s] = true;
				}
			}
		}
		json_t* varJ = json_object_get(rootJ, "partVariation");
		if (varJ && json_is_array(varJ)) {
			for (int i = 0; i < PARTS && i < (int)json_array_size(varJ); i++) {
				json_t* v = json_array_get(varJ, i);
				if (v && (json_is_real(v) || json_is_integer(v))) partVariation[i] = clampf((float)json_number_value(v), 0.f, 1.f);
			}
		}
		json_t* divJ = json_object_get(rootJ, "partClockDiv");
		if (divJ && json_is_array(divJ)) {
			for (int i = 0; i < PARTS && i < (int)json_array_size(divJ); i++) {
				json_t* v = json_array_get(divJ, i);
				if (v && json_is_integer(v)) {
					int d = (int)json_integer_value(v);
					if (d == 1 || d == 2 || d == 4 || d == 8) partClockDiv[i] = d;
					else partClockDiv[i] = clockDivFromParam(clamp(d, 0, 3));
				}
			}
		}
		json_t* ratJ = json_object_get(rootJ, "partRatchet");
		if (ratJ && json_is_array(ratJ)) {
			for (int i = 0; i < PARTS && i < (int)json_array_size(ratJ); i++) {
				json_t* v = json_array_get(ratJ, i);
				if (v && json_is_integer(v)) partRatchet[i] = clamp((int)json_integer_value(v), 1, 4);
			}
		}
		{
			json_t* v = json_object_get(rootJ, "shiftBarCounter");
			if (v && json_is_integer(v)) shiftBarCounter = clamp((int)json_integer_value(v), 0, 1024);
			v = json_object_get(rootJ, "patternAdvanceOffset");
			if (v && json_is_integer(v)) patternAdvanceOffset = clamp((int)json_integer_value(v), 0, 1000000);
			v = json_object_get(rootJ, "lockedBank");
			if (v && json_is_integer(v)) lockedBank = clamp((int)json_integer_value(v), 0, BANKS - 1);
			v = json_object_get(rootJ, "lockedPattern");
			if (v && json_is_integer(v)) lockedPattern = clamp((int)json_integer_value(v), 0, 7);
			v = json_object_get(rootJ, "lockedValid");
			if (v && json_is_boolean(v)) lockedValid = json_boolean_value(v);
		}
		prevPatternLock = isPatternLocked();
		prevShiftOn = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
		prevShiftBars = clamp((int)std::round(sanitizef(params[PATTERN_SHIFT_BARS_PARAM].getValue())), 1, 64);
		heldLength = computeEffectiveLength();
		heldSwing = computeEffectiveSwing();
		// Reset transient playback state after load/import.
		for (int i = 0; i < PARTS; i++) {
			partStepCounter[i] = 0;
			ratchetRemaining[i] = 0;
			ratchetTimer[i] = 0.f;
			ratchetInterval[i] = 0.f;
			ratchetVelocity[i] = 0.f;
		}
		phase = 0.f;
		if (currentStep >= heldLength) currentStep = 0;
		syncEditorFromCustom();
		syncVariationFromPart();
		syncDivRatchetFromPart();
	}

	void onReset(const Module::ResetEvent& e) override {
		Module::onReset(e);
		shiftBarCounter = 0;
		patternAdvanceOffset = 0;
		lockedValid = false;
		prevPatternLock = false;
		prevShiftOn = false;
		prevShiftBars = 4;
		heldLength = computeEffectiveLength();
		heldSwing = computeEffectiveSwing();
		customSourceName = "Fresh custom pattern";
		// Force a clean editor resync so reset/default param values are never
		// interpreted as a user edit that could overwrite the custom pattern.
		lastEditPart = -1;
		lastEditStep = -1;
		lastEditEnabled = -1;
		lastEditGhost = -1;
		lastEditBar = -1;
		lastVarPart = -1;
		lastVarAmount = -1.f;
		lastBank = -1;
		lastPattern = -1;
		lastDivPart = -1;
		lastRatPart = -1;
		lastDivValue = -1;
		lastRatValue = -1;
		for (int i = 0; i < 16; i++) lastStepButtons[i] = 0;
		suppressStepButtonApply = false;
		syncEditorFromCustom();
		syncVariationFromPart();
		syncDivRatchetFromPart();
	}

	void onRandomize(const Module::RandomizeEvent& e) override {
		// Pattern Lock blocks Rack Randomize entirely, as in MSQ and DSQ.
		// The new Shift controls also have randomization disabled at
		// config time (switches) or explicitly (Bars knob).
		if (isPatternLocked())
			return;
		Module::onRandomize(e);
	}
};

struct TropicStepSourceDisplay : TransparentWidget {
	TropicStep* module = nullptr;
	TropicStepSourceDisplay() {
		box.size = Vec(280.f, 14.f);
	}
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		std::string text = "Source: Fresh custom pattern";
		if (module) text = "Source: " + module->customSourceName;
		if (text.size() > 56) text = text.substr(0, 53) + "...";
		std::shared_ptr<window::Font> font = APP->window ? APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf")) : nullptr;
		if (font) nvgFontFaceId(args.vg, font->handle);
		nvgFontSize(args.vg, 9.f);
		nvgFillColor(args.vg, nvgRGBA(0x22, 0x22, 0x22, 0xff));
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgText(args.vg, 0.f, box.size.y * 0.5f, text.c_str(), NULL);
	}
};

struct TropicStepWidget : ModuleWidget {
	TropicStepWidget(TropicStep* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/TropicStep.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Panel redesign (2026-12-12, Chunk 2): 300px panel, horizontal bands in
		// signal/transport order. Creation order matches panel-position order
		// (top-to-bottom bands, left-to-right within each band) so native Rack
		// tabbing and RackAccess panel-sort tabbing agree. The 16-step grid is
		// a single row with nothing interposed between steps.

		// Transport band
		addParam(createParamCentered<CKSS>(Vec(20.f, 38.f), module, TropicStep::CLOCK_SOURCE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(57.f, 38.f), module, TropicStep::BPM_PARAM));
		addParam(createParamCentered<VCVButton>(Vec(94.f, 38.f), module, TropicStep::RUN_PARAM));
		addParam(createParamCentered<CKSS>(Vec(131.f, 38.f), module, TropicStep::RUN_SOURCE_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(168.f, 38.f), module, TropicStep::CLOCK_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(205.f, 38.f), module, TropicStep::RUN_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(242.f, 38.f), module, TropicStep::RESET_INPUT));

		// Pattern band (knobs/switches, then their CV inputs)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(20.f, 64.f), module, TropicStep::PATTERN_BANK_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(57.f, 64.f), module, TropicStep::PATTERN_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(94.f, 64.f), module, TropicStep::LENGTH_PARAM));
		addParam(createParamCentered<CKSS>(Vec(131.f, 64.f), module, TropicStep::PATTERN_LOCK_PARAM));
		addParam(createParamCentered<CKSS>(Vec(168.f, 64.f), module, TropicStep::PATTERN_SHIFT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(205.f, 64.f), module, TropicStep::PATTERN_SHIFT_BARS_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(20.f, 90.f), module, TropicStep::PATTERN_BANK_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(57.f, 90.f), module, TropicStep::PATTERN_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(94.f, 90.f), module, TropicStep::LENGTH_CV_INPUT));

		// Variation band
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(20.f, 116.f), module, TropicStep::VARIATION_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(Vec(57.f, 116.f), module, TropicStep::VARIATION_AMOUNT_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(94.f, 116.f), module, TropicStep::VARIATION_AMOUNT_CV_INPUT));
		addParam(createParamCentered<RoundBlackKnob>(Vec(131.f, 116.f), module, TropicStep::SWING_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(168.f, 116.f), module, TropicStep::SWING_CV_INPUT));

		// Step editor band (selectors and details, then triggers/utilities)
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(20.f, 142.f), module, TropicStep::EDIT_PART_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(57.f, 142.f), module, TropicStep::EDIT_STEP_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(94.f, 142.f), module, TropicStep::EDIT_BAR_PARAM));
		addParam(createParamCentered<CKSS>(Vec(131.f, 142.f), module, TropicStep::EDIT_STEP_ENABLED_PARAM));
		addParam(createParamCentered<CKSS>(Vec(168.f, 142.f), module, TropicStep::EDIT_STEP_GHOST_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(205.f, 142.f), module, TropicStep::EDIT_CLOCK_DIV_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(Vec(242.f, 142.f), module, TropicStep::EDIT_RATCHET_PARAM));
		addInput(createInputCentered<PJ301MPort>(Vec(279.f, 142.f), module, TropicStep::RATCHET_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(20.f, 168.f), module, TropicStep::RANDOMIZE_TRIGGER_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(57.f, 168.f), module, TropicStep::PATTERN_ADVANCE_TRIGGER_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(94.f, 168.f), module, TropicStep::GLOBAL_PROBABILITY_CV_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(131.f, 168.f), module, TropicStep::CLOCK_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(168.f, 168.f), module, TropicStep::RESET_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(205.f, 168.f), module, TropicStep::END_OF_PATTERN_OUTPUT));

		// Step grid: one row of 16 (selected bar/part), nothing interposed
		for (int i = 0; i < 16; i++) {
			float x = 16.f + (float)i * 17.f;
			addParam(createParamCentered<CKSSThree>(Vec(x, 194.f), module, TropicStep::STEP_BUTTON_PARAM + i));
		}

		// Parts 1-8 (complete per part: mute, solo, accent, probability, CVs, output)
		for (int i = 0; i < TropicStep::PARTS; i++) {
			float y = 220.f + (float)i * 20.f;
			addParam(createParamCentered<CKSS>(Vec(30.f, y), module, TropicStep::MUTE_PARAM + i));
			addParam(createParamCentered<CKSS>(Vec(67.f, y), module, TropicStep::SOLO_PARAM + i));
			addParam(createParamCentered<Trimpot>(Vec(104.f, y), module, TropicStep::ACCENT_PARAM + i));
			addParam(createParamCentered<Trimpot>(Vec(141.f, y), module, TropicStep::PROBABILITY_PARAM + i));
			addInput(createInputCentered<PJ301MPort>(Vec(178.f, y), module, TropicStep::ACCENT_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(Vec(215.f, y), module, TropicStep::PROBABILITY_CV_INPUT + i));
			addOutput(createOutputCentered<PJ301MPort>(Vec(252.f, y), module, TropicStep::PART_OUTPUT + i));
		}
		TropicStepSourceDisplay* sourceDisplay = createWidget<TropicStepSourceDisplay>(Vec(10.f, 366.f));
		sourceDisplay->module = module;
		addChild(sourceDisplay);
	}

	void appendContextMenu(Menu* menu) override {
		TropicStep* m = dynamic_cast<TropicStep*>(module);
		if (!m) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Custom pattern source: " + m->customSourceName));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Undo last pattern edit (one level)", "", [=]() {
			m->restoreUndoPatternSnapshot();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Clear selected custom part", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int p = clamp((int)std::round(m->params[TropicStep::EDIT_PART_PARAM].getValue()) - 1, 0, TropicStep::PARTS - 1);
			for (int s = 0; s < TropicStep::MAX_STEPS; s++) {
				m->customPattern[p].step[s] = false;
				m->customPattern[p].ghost[s] = false;
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Copy current pattern to custom (editable)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int bank = m->bankIndex();
			int pat = m->patternIndex(bank);
			m->customSourceName = m->sourceLabelForBankPattern(bank, pat);
			for (int part = 0; part < TropicStep::PARTS; part++) {
				for (int step = 0; step < TropicStep::MAX_STEPS; step++) {
					m->customPattern[part].step[step] = m->getBaseStep(bank, pat, part, step);
					m->customPattern[part].ghost[step] = m->getBaseGhost(bank, pat, part, step);
				}
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Clear all custom pattern steps", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			for (int p = 0; p < TropicStep::PARTS; p++) {
				for (int s = 0; s < TropicStep::MAX_STEPS; s++) {
					m->customPattern[p].step[s] = false;
					m->customPattern[p].ghost[s] = false;
				}
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Copy selected custom part to all parts", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int src = clamp((int)std::round(m->params[TropicStep::EDIT_PART_PARAM].getValue()) - 1, 0, TropicStep::PARTS - 1);
			for (int p = 0; p < TropicStep::PARTS; p++) {
				if (p == src) continue;
				m->customPattern[p] = m->customPattern[src];
			}
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Randomize selected custom part (25% density)", "", [=]() {
			m->randomizeSelectedPart();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Bar/step editing (custom pattern)"));
			menu->addChild(createMenuItem("Copy selected bar (all parts)", "", [=]() {
			int bank = m->bankIndex();
			int pat = m->patternIndex(bank);
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int part = 0; part < TropicStep::PARTS; part++) {
				for (int i = 0; i < 16; i++) {
					m->barClipboard[part].step[i] = m->getBaseStep(bank, pat, part, start + i);
					m->barClipboard[part].ghost[i] = m->getBaseGhost(bank, pat, part, start + i);
				}
			}
			m->hasBarClipboard = true;
		}));
		menu->addChild(createMenuItem("Cut selected bar (all parts)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int part = 0; part < TropicStep::PARTS; part++) {
				for (int i = 0; i < 16; i++) {
					m->barClipboard[part].step[i] = m->customPattern[part].step[start + i];
					m->barClipboard[part].ghost[i] = m->customPattern[part].ghost[start + i];
					m->customPattern[part].step[start + i] = false;
					m->customPattern[part].ghost[start + i] = false;
				}
			}
			m->hasBarClipboard = true;
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Paste bar to selected bar (all parts)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			if (!m->hasBarClipboard) return;
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int part = 0; part < TropicStep::PARTS; part++) {
				for (int i = 0; i < 16; i++) {
					m->customPattern[part].step[start + i] = m->barClipboard[part].step[i];
					m->customPattern[part].ghost[start + i] = m->barClipboard[part].ghost[i];
				}
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Clear selected bar (all parts)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int part = 0; part < TropicStep::PARTS; part++) {
				for (int i = 0; i < 16; i++) {
					m->customPattern[part].step[start + i] = false;
					m->customPattern[part].ghost[start + i] = false;
				}
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
			menu->addChild(createMenuItem("Copy selected bar (selected part)", "", [=]() {
			int bank = m->bankIndex();
			int pat = m->patternIndex(bank);
			int part = m->editPartIndex();
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int i = 0; i < 16; i++) {
				m->partBarClipboard.step[i] = m->getBaseStep(bank, pat, part, start + i);
				m->partBarClipboard.ghost[i] = m->getBaseGhost(bank, pat, part, start + i);
			}
			m->hasPartBarClipboard = true;
		}));
		menu->addChild(createMenuItem("Cut selected bar (selected part)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int part = m->editPartIndex();
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int i = 0; i < 16; i++) {
				m->partBarClipboard.step[i] = m->customPattern[part].step[start + i];
				m->partBarClipboard.ghost[i] = m->customPattern[part].ghost[start + i];
				m->customPattern[part].step[start + i] = false;
				m->customPattern[part].ghost[start + i] = false;
			}
			m->hasPartBarClipboard = true;
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Paste bar to selected bar (selected part)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			if (!m->hasPartBarClipboard) return;
			int part = m->editPartIndex();
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int i = 0; i < 16; i++) {
				m->customPattern[part].step[start + i] = m->partBarClipboard.step[i];
				m->customPattern[part].ghost[start + i] = m->partBarClipboard.ghost[i];
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Clear selected bar (selected part)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int part = m->editPartIndex();
			int bar = m->editBarIndex();
			int start = bar * 16;
			for (int i = 0; i < 16; i++) {
				m->customPattern[part].step[start + i] = false;
				m->customPattern[part].ghost[start + i] = false;
			}
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Copy selected step (selected part)", "", [=]() {
			int part = m->editPartIndex();
			int step = m->editStepIndex();
			m->stepClipboard = m->customPattern[part].step[step];
			m->stepClipboardGhost = m->customPattern[part].ghost[step];
			m->hasStepClipboard = true;
		}));
		menu->addChild(createMenuItem("Cut selected step (selected part)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int part = m->editPartIndex();
			int step = m->editStepIndex();
			m->stepClipboard = m->customPattern[part].step[step];
			m->stepClipboardGhost = m->customPattern[part].ghost[step];
			m->hasStepClipboard = true;
			m->customPattern[part].step[step] = false;
			m->customPattern[part].ghost[step] = false;
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Paste step to selected step (selected part)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			if (!m->hasStepClipboard) return;
			int part = m->editPartIndex();
			int step = m->editStepIndex();
			m->customPattern[part].step[step] = m->stepClipboard;
			m->customPattern[part].ghost[step] = m->stepClipboardGhost;
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(createMenuItem("Clear selected step (selected part)", "", [=]() {
			if (m->isPatternLocked()) return;
			m->saveUndoPatternSnapshot();
			int part = m->editPartIndex();
			int step = m->editStepIndex();
			m->customPattern[part].step[step] = false;
			m->customPattern[part].ghost[step] = false;
			m->params[TropicStep::PATTERN_BANK_PARAM].setValue(3.f);
			m->params[TropicStep::PATTERN_PARAM].setValue(0.f);
			m->syncEditorFromCustom();
		}));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Reset playback position", "", [=]() { m->resetPatternState(); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Export module config JSON...", "", [=]() {
			json_t* rootJ = m->dataToJson();
			if (!rootJ) return;
			char* path = osdialog_file(OSDIALOG_SAVE, NULL, "tropic-step-config.json", NULL);
			if (path) {
				FILE* f = std::fopen(path, "w");
				if (f) { json_dumpf(rootJ, f, JSON_INDENT(2)); std::fclose(f); }
				free(path);
			}
			json_decref(rootJ);
		}));
		menu->addChild(createMenuItem("Import module config JSON...", "", [=]() {
			if (m->isPatternLocked()) return;
			char* path = osdialog_file(OSDIALOG_OPEN, NULL, NULL, NULL);
			if (path) {
				json_error_t err;
				json_t* rootJ = json_load_file(path, 0, &err);
				if (rootJ) {
					m->dataFromJson(rootJ);
					json_decref(rootJ);
				}
				free(path);
			}
		}));
	}
};

Model* modelTropicStep = createModel<TropicStep, TropicStepWidget>("TropicStep");
