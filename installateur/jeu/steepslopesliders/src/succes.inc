
// Les succès du portage, gardés sur le PC (runtime/achievements.cpp). Le jeu dit tout lui-même : à chaque réception, sa
// qualité (0600DAA0) puis ce que le saut a valu (0600D75C) ; à l'arrivée, le temps, les points et les records (0600C33C)
constexpr uint32_t kTime = 0x06078A04, kRunMode = 0x06078BAC, kCopy = 0x06078BB8, kSurfer = 0x06078A10, kOther = 0x06078ADC;
constexpr uint32_t kTricks = 0x06079320, kKept = 0x06078570, kLimits = 0x06060EDC; // figures ; bloc sauvegardé ; temps limites
constexpr uint32_t kAlpine = 3, kLowGravity = 10, kCourses = 11, kSecond30 = 30; // (le chrono : 30 par seconde)

const std::vector<satrecomp::Achievement> kAchievements = {
    {"first", "First Tracks", "Finish a course within its time limit."},
    {"tour", "World Tour", "Finish each of the seven courses within its time limit.", 7},
    {"dawn", "Early Bird", "Finish a course at dawn."},
    {"night", "Night Rider", "Finish a course at night."},
    {"storm", "Storm Chaser", "Finish a course in a storm."},
    {"clock", "Around the Clock", "Finish courses at dawn, by day, at dusk and at night.", 4},
    {"grab", "Hold On", "Land a grab."},
    {"spin360", "Full Turn", "Land a 360."},
    {"spin540", "And a Half", "Land a 540."},
    {"spin720", "Dizzy", "Land a 720."},
    {"flip", "Upside Down", "Land a flip."},
    {"twist", "Twisted", "Land a flip with a twist."},
    {"grabs", "Both Hands", "Land two different grabs in one jump."},
    {"show", "The Whole Show", "Land a flip, a 360 and a grab in one jump."},
    {"big", "Big One", "Score 300 points in one jump."},
    {"five", "High Five", "Finish a run with five scoring jumps."},
    {"smooth", "Smooth Operator", "Finish a run with five scoring jumps and not one rough landing."},
    {"score500", "Crowd Pleaser", "Score 500 trick points in a run."},
    {"score1000", "Show Time", "Score 1000 trick points in a run."},
    {"score1500", "Legend", "Score 1500 trick points in a run."},
    {"record", "Top of the List", "Set a new best time or a new best trick score."},
    {"times", "Faster than the Pros", "Beat the game's own best time on each of the seven courses.", 7},
    {"tricks", "The Judges Stand Up", "Beat the game's own best trick score on the six trick courses.", 6},
    {"gates", "Clean Line", "Finish ALPINE without missing a gate."},
    {"shadow", "Shadow Racer", "Cross the line ahead of the copy-player."},
    {"rider", "New Face", "Finish a course with one of the hidden riders."},
    {"riders", "Full Lodge", "Finish a course with each of the first eight riders.", 8},
    {"secret", "Off the Map", "Finish a secret course."},
    {"gravity", "Moonwalk", "Finish the secret half pipe where gravity is low."},
    {"stranger", "Who is That?", "Finish a course with a secret character."},
    {"all", "King of the Mountain", "Earn every other achievement.", 30},
};

void CountEarned() { // pour le dernier : tous les autres
    const auto list = satrecomp::AchievementList();
    satrecomp::AchievementCount("all", static_cast<int>(std::count_if(list.begin(), list.end() - 1, [](const satrecomp::AchievementLine &line) { return line.earned; })));
}

struct {
    int32_t time = 0;       // le chrono à l'image d'avant
    bool whole = false;     // la course est suivie depuis son départ (pas reprise d'une sauvegarde instantanée)
    bool rough = false, gate = false, over = false, ahead = false;
    uint32_t landing = 0;   // 0 : propre ; 1 : de travers ; 2 : ratée
} g_run;

bool Live(uint32_t surfer) { // une course du joueur : ni replay, ni démonstration, ni le copy-player
    return Ram32(kRunMode) == 0 && static_cast<int32_t>(Ram32(surfer)) <= 0;
}
void SayRun(const char *what, int a, int b, int c, int d) {
    static const bool say = getenv("SSS_SUCCES") != nullptr; // (essai : journal)
    if (say && !satrecomp::RunningAhead()) {
        fprintf(stderr, "succes: %s %d %d %d %d\n", what, a, b, c, d);
    }
}

bool Landing(Guest &guest) { // r4 : le surfeur, r5 : la qualité
    if (Live(guest.R(4))) {
        g_run.landing = guest.R(5);
        g_run.rough = g_run.rough || g_run.landing != 0;
        SayRun("reception", static_cast<int>(g_run.landing), 0, 0, 0);
    }
    return false;
}
bool Judged(Guest &guest) { // le saut vient d'être compté
    if (!Live(guest.R(4))) {
        return false;
    }
    const int points = static_cast<int>(Ram32(kTricks + 12)), halves = static_cast<int>(Ram32(kTricks + 56)), flip = static_cast<int>(Ram32(kTricks + 60));
    const bool grab = Ram32(kTricks + 48) != 0, second = Ram32(kTricks + 52) != 0;
    SayRun("saut", points, halves, flip, grab + second);
    if (g_run.landing > 1) {
        return false;
    }
    const auto earn = [](bool when, const char *name) {
        if (when) {
            satrecomp::EarnAchievement(name);
        }
    };
    earn(grab, "grab");
    earn(second, "grabs");
    earn(halves >= 2, "spin360");
    earn(halves >= 3, "spin540");
    earn(halves >= 4, "spin720");
    earn(flip >= 1, "flip");
    earn(flip >= 2, "twist");
    earn(flip >= 1 && halves >= 2 && grab, "show");
    earn(points >= 300, "big");
    CountEarned();
    return false;
}
bool GateMissed(Guest &) {
    g_run.gate = true;
    SayRun("porte", 0, 0, 0, 0);
    return false;
}
bool Finished(Guest &) { // avant que le jeu ne range le temps et les points dans ses records
    const uint32_t course = Ram32(kCourse), rider = Ram32(kSurfer + 4) & 0xFF;
    const auto time = static_cast<int32_t>(Ram32(kTime)), score = static_cast<int32_t>(Ram32(kTricks + 20)), jumps = static_cast<int32_t>(Ram32(kTricks + 24));
    if (!Live(kSurfer) || course >= kCourses) {
        return false;
    }
    SayRun("arrivee", static_cast<int>(course), time, score, jumps);
    SayRun("suivi", g_run.whole, g_run.rough, g_run.gate, g_run.ahead);
    if (time > static_cast<int32_t>(Ram32(kLimits + course * 4))) {
        return false;
    }
    const auto Earn = satrecomp::EarnAchievement;
    Earn("first");
    if (course <= kLastWild) {
        const uint32_t minute = Ram32(kRaceTime), part = DayPart(minute); // nuit, aube, jour, soir
        satrecomp::AchievementMark("tour", static_cast<int>(course));
        satrecomp::AchievementMark("clock", static_cast<int>(part));
        if (part < 2) {
            Earn(part == 1 ? "dawn" : "night");
        }
        if (satrecomp::FeatureOn("daytime") && SnowLevel(minute) == 4) {
            Earn("storm");
        }
        // (les meilleurs temps et points inscrits d'origine sur le disque, piste par piste)
        static constexpr int kTimes30[] = {100, 100, 40, 90, 100, 120, 70}, kScores[] = {1200, 1000, 1000, 0, 600, 800, 800};
        if (time < kTimes30[course] * static_cast<int>(kSecond30)) {
            satrecomp::AchievementMark("times", static_cast<int>(course));
        }
        if (kScores[course] && score > kScores[course]) {
            satrecomp::AchievementMark("tricks", static_cast<int>(course));
        }
    } else {
        Earn("secret");
        if (course == kLowGravity) {
            Earn("gravity");
        }
    }
    if (rider < 8) {
        satrecomp::AchievementMark("riders", static_cast<int>(rider));
        if (rider == 3 || rider == 4 || rider == 6 || rider == 7) {
            Earn("rider");
        }
    }
    if (rider > 7) {
        Earn("stranger");
    } else if (time < static_cast<int32_t>(Ram32(kKept + 52 + course * 20)) || score > static_cast<int32_t>(Ram32(kKept + 272 + course * 20))) {
        Earn("record"); // (le jeu n'inscrit pas les personnages au-delà de 11)
    }
    if (jumps >= 5) {
        Earn("five");
        if (g_run.whole && !g_run.rough) {
            Earn("smooth");
        }
    }
    for (const auto &[points, name] : {std::pair{500, "score500"}, std::pair{1000, "score1000"}, std::pair{1500, "score1500"}}) {
        if (score >= points) {
            Earn(name);
        }
    }
    if (course == kAlpine && g_run.whole && !g_run.gate) {
        Earn("gates");
    }
    if (g_run.whole && g_run.ahead) {
        Earn("shadow");
    }
    CountEarned();
    return false;
}

void FollowRun() { // une image d'écran de plus
    static unsigned serial = 0;
    if (serial != satrecomp::PlaySerial()) { // (un état chargé : la course n'est plus suivie)
        serial = satrecomp::PlaySerial();
        g_run = {};
    }
    const auto time = static_cast<int32_t>(Ram32(kTime));
    if (Ram32(kRunMode) == 0) {
        if (time <= 0) {
            g_run = {};
            g_run.whole = true;
        } else if (time < g_run.time || time > g_run.time + 40) { // (une porte ratée ajoute une seconde)
            g_run.whole = false;
        }
        g_run.time = time;
        if (!g_run.over && Ram32(kSurfer + 200) != 0) { // le joueur passe la ligne
            g_run.over = true;
            g_run.ahead = Ram32(kCopy) == 1 && Ram32(kOther + 200) == 0;
        }
    } else {
        g_run.whole = false;
    }
}
