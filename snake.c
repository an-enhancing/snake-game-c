/*
 * snake.c：使用 C11 编写的单文件终端贪吃蛇程序。
 *
 * 编译示例：
 *   Windows（MinGW）：gcc -std=c11 -Wall -Wextra -pedantic snake.c -o snake.exe
 *   Linux/macOS：cc -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -pedantic snake.c -o snake
 * 请在含有 maps/training.snake 的项目目录中运行；地图由外部文件提供。
 * 排行榜和回放文件由游戏运行时按需读写，不是编译所需的源文件。
 *
 * 阅读顺序：数据结构 → 基础工具 → 食物 → 地图 → 扩展辅助函数 → 单步更新
 *           → 自动寻路 → 排行榜与回放 → 平台适配 → 显示与游戏循环 → 菜单。
 * 坐标以左上角为原点，x 向右增加，y 向下增加；body[0] 始终是蛇头。
 * 地形、蛇身和食物分开保存；绘图时叠加显示，移动不会修改底层墙壁。
 *
 * 选做编号对应 Project.pdf 第 6.4 节：
 *   1 随机食物；2 逐步加速；3 特殊食物；4 障碍物；
 *   5 排行榜；6 游戏回放；7 BFS 自动寻路；8 撤销上一步。
 * 每项选做可能分布在结构字段、辅助函数、核心逻辑和界面入口等多个位置。
 * 这些位置分别用“选做N：……开始/结束”标记。
 *
 * 动态内存由相应对象持有：Game 持有地图、蛇身和障碍物；History 持有快照
 * 数组及各快照独立的蛇身副本；TurnList 持有转向记录数组，退出前分别释放。
 * 核心 step_game() 不直接操作终端，可由测试程序构造状态后单独调用。
 * 辅助工具：ChatGPT / Codex 协助查找头文件内容、中文注释、任务书核对、缺陷修正和测试设计。
 */

#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L /* 声明 POSIX 单调时钟与终端接口。 */
#endif
#endif

/* 一、头文件。标准库用于字符判断、错误说明、整数边界、输入输出、内存与时间操作。 */
#include <ctype.h>
#include <errno.h> /* errno 和 strerror 配合报告文件打开失败原因。 */
#include <limits.h> /* INT_MIN、INT_MAX 用于整数范围校验。 */
#include <stdio.h> /* 菜单、文件读写及终端字符输出。 */
#include <stdlib.h> /* 动态内存、数值转换、排序和退出清理。 */
#include <string.h> /* 内存复制、清零以及字符串处理。 */
#include <time.h> /* 非 Windows 分支中的时间结构和等待。 */

/*
 * Windows 使用 conio.h 的即时按键接口及 windows.h 的等待接口；其他系统使用终端和文件描述符接口。
 * 这些平台差异集中在后面的平台适配区，游戏状态更新不依赖具体终端。
 */
#ifdef _WIN32
#include <conio.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/time.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

/* 二、固定配置。所有资源路径均相对于启动程序时的工作目录，而非源文件所在目录。 */
#define MAP_PATH       "maps/training.snake" /* 地图文件必须由外部资源提供。 */
#define SCORE_PATH     "snake_scores.txt" /* 选做5使用的前五名记录文件。 */
#define REPLAY_PATH    "snake_replay.txt" /* 选做6使用的最近一局操作记录。 */
#define MAX_MAP_CELLS  1000 /* 地图最大格数：40 × 25。 */
#define MAX_SCORES     5 /* 排行榜只保留五条记录。 */
#define MAX_HISTORY    1000 /* 撤销历史最多保留一千个状态。 */
#define MAP_LINE_CAP (MAX_MAP_CELLS * 24 + 64) /* 最大蛇身的整行坐标容量。 */
#define MAX_GAME_STEPS 1000000 /* 防止步数溢出，并限制损坏回放的执行时长。 */
#define SPECIAL_LIFE   10 /* 选做3：特殊食物最多存活十个未吃到它的移动步。 */

/* 三、基础类型。Point 表示一个格子的坐标；后续数组均以格子为单位保存位置。 */
typedef struct { int x, y; } Point; /* 一个坐标同时保存列号 x 和行号 y。 */
/* 方向枚举按“上、右、下、左”排列，便于用下标取位移，也便于用加 2 取模判断反向。 */
typedef enum { DIR_UP, DIR_RIGHT, DIR_DOWN, DIR_LEFT } Direction;
/* 选做3：特殊食物类型开始。FOOD_NONE 也用于表示胜利后已无待生成食物。 */
typedef enum { FOOD_NONE, FOOD_NORMAL, FOOD_SPECIAL } FoodType;
/*
 * 选做3：特殊食物类型结束。
 * 游戏状态用枚举区分运行、暂停、胜利、失败和主动退出，避免用数字猜测含义。
 */
typedef enum { GAME_RUNNING, GAME_PAUSED, GAME_WON, GAME_LOST, GAME_QUIT } GameStatus;
/* 单独保存结束原因，不把无路可达、内存不足等情况误报为碰撞。 */
typedef enum {
    END_NONE, END_WALL, END_BOUNDARY, END_BODY, END_OBSTACLE,
    END_GOAL, END_FULL, END_QUIT, END_NO_PATH, END_MEMORY, END_LIMIT
} EndReason;

/*
 * Game：一局游戏的完整状态。指针字段对应动态内存，必须由 free_game() 统一释放。
 * 函数收到 Game * 后可直接修改本局；const Game * 只用于读取状态。
 */
typedef struct {
    int width, height, goal, interval_ms; /* 地图尺寸、目标吃食物数和基础更新间隔（毫秒）。 */
    char *terrain;                    /* 按行展开的地形数组，仅保存 '#' 墙和 '.' 空地。 */
    Point *body;                      /* 动态蛇身数组：下标 0 为头，length-1 为尾。 */
    int length, initial_length; /* 当前蛇长与初始蛇长，便于核对增长关系。 */
    Direction direction; /* 当前已经采用的移动方向。 */
    Point food; /* 当前唯一食物的坐标；无食物时不使用该坐标。 */
    FoodType food_type; /* 普通、特殊或无食物。 */
    int food_age; /* 特殊食物年龄，重新生成食物时归零。 */
    int normal_eaten, special_eaten; /* 分别统计两类食物，合计即吃食物总数。 */
    int score, steps; /* 累计分数与有效更新步数，碰撞那一步也计数。 */
    GameStatus status; /* 暂停和结束状态用于阻止继续推进。 */
    EndReason reason; /* 未结束为 END_NONE，结束时保存具体原因。 */
    /* 选做1、2、3、4：模式开关开始。为 0 时关闭，对应模式选择键分别为 R、A、S、X。 */
    int random_food, acceleration, special_food, obstacle_mode; /* 选做1/2/3/4的开关，零值均表示关闭。 */
    /*
     * 选做1、2、3、4：模式开关结束。
     * 选做6、7、8：模式开关开始，对应回放、自动寻路和撤销。
     */
    int auto_mode, replay_mode, undo_mode; /* 选做7/6/8的开关。 */
    /*
     * 选做6、7、8：模式开关结束。
     * 选做1：随机数种子与状态开始。种子描述初态，rng_state 保存当前生成位置。
     */
    unsigned int seed; /* 默认种子为 1；随机模式入口可设置其他种子。 */
    unsigned int rng_state; /* 已调用 rand() 的次数；配合种子可重建序列并支持撤销。 */
    /*
     * 选做1：随机数种子与状态结束。
     * 选做4：障碍物记录开始。与地形使用同样的下标，0 表示无障碍，1 表示有障碍。
     */
    unsigned char *obstacles; /* 独立覆盖层，释放时与 terrain 分开处理。 */
/* 选做4：障碍物记录结束。 */
} Game;

/*
 * 选做8：撤销数据结构开始。
 * Snapshot 只保存每一步会变化的状态；地图、目标、固定障碍物和模式开关在一局内不变。
 * body 必须拥有独立副本，不能与 Game 的 body 共用，否则后续移动会破坏历史状态。
 */
typedef struct {
    Point *body; /* 历史蛇身副本，由该快照单独拥有。 */
    int length; /* 副本的有效节数。 */
    Direction direction; /* 撤销时恢复原朝向。 */
    Point food; /* 撤销时恢复原食物位置。 */
    FoodType food_type; /* 撤销时恢复食物类别。 */
    int food_age, normal_eaten, special_eaten, score, steps; /* 特殊食物年龄及所有统计一并恢复。 */
    GameStatus status; /* 恢复当时的运行或结束状态。 */
    EndReason reason; /* 同时恢复结束原因。 */
    unsigned int rng_state; /* 确保随机模式撤销后能重现下一次食物生成。 */
} Snapshot;

typedef struct { Snapshot *items; int count, capacity; } History; /* 动态数组模拟栈；count 为已用数量，capacity 为容量。 */
/*
 * 选做8：撤销数据结构结束。
 * 选做5：排行榜记录结构开始。每条记录包含分数、吃食物总数、更新步数。
 */
typedef struct { int score, eaten, steps; } ScoreEntry;
/*
 * 选做5：排行榜记录结构结束。
 * 选做6：转向记录结构开始。step 是从 1 开始的更新步号，direction 是该步方向。
 */
typedef struct { int step; Direction direction; } TurnRecord;
/* 选做6：除转向外，保存模式、地图指纹和原局最终结果。 */
typedef struct {
    unsigned int seed, modes, map_hash, rng_calls;
    int score, length, steps, eaten; /* 原局结束统计。 */
    GameStatus status;
    EndReason reason;
} ReplayInfo;
typedef struct {
    TurnRecord *items;
    int count, capacity;
    ReplayInfo info;
} TurnList; /* 动态转向数组及回放校验信息。 */

/*
 * 选做6：转向记录结构结束。
 * 四、坐标与方向工具。二维位置按“行号 × 宽度 + 列号”映射为一维数组下标。
 * cell_index() 只做换算，调用者须先确保坐标有效，再访问数组。
 */
static int cell_index(const Game *g, int x, int y) { return y * g->width + x; }
/* 判断位置是否落在地图范围内；边缘未封墙时，也靠此函数避免越界访问。 */
static int inside(const Game *g, int x, int y) {
    return x >= 0 && y >= 0 && x < g->width && y < g->height;
}
/* 比较两个格子是否相同；按字段比较，避免依赖结构体内存布局。 */
static int same_point(Point a, Point b) { return a.x == b.x && a.y == b.y; }

/*
 * 将 W/A/S/D 转成方向，不区分大小写。
 * ok 是输出参数：识别成功写 1，非法键写 0；失败时返回值只是占位值，不应据此转向。
 */
static Direction direction_from_char(char c, int *ok) {
    *ok = 1;
    /* 先转为 unsigned char，再调用 toupper，满足字符处理函数的参数范围要求。 */
    switch (toupper((unsigned char)c)) {
        case 'W': return DIR_UP;
        case 'D': return DIR_RIGHT;
        case 'S': return DIR_DOWN;
        case 'A': return DIR_LEFT;
        default: *ok = 0; return DIR_RIGHT;
    }
}

/* 把方向枚举转换成记录文件使用的 W/D/S/A；调用者保证 d 是有效的枚举值。 */
static char direction_char(Direction d) {
    static const char chars[] = {'W', 'D', 'S', 'A'};
    return chars[d];
}

/* 按方向计算相邻格并返回副本，不直接修改蛇身；可用于移动、地图校验及 BFS 搜索。 */
static Point moved_point(Point p, Direction d) {
    static const int dx[] = {0, 1, 0, -1};
    static const int dy[] = {-1, 0, 1, 0};
    p.x += dx[d]; p.y += dy[d];
    return p;
}

/* 在四个顺时针方向中相差两个位置就是掉头，例如上与下、右与左。 */
static int is_opposite(Direction a, Direction b) { return ((int)a + 2) % 4 == (int)b; }

/* 统一释放本局拥有的动态数组。free(NULL) 合法，因此初始化失败后也可复用此函数清理。 */
static void free_game(Game *g) {
    if (!g) return;
    free(g->terrain); free(g->body); free(g->obstacles);
    memset(g, 0, sizeof(*g));
/* 结构体被清零后，指针都恢复为 NULL，避免再次清理时重复释放旧地址。 */
}

/*
 * 检查 p 是否被蛇占据。allow_tail 为 1 时排除最后一节，用于普通移动的旧尾例外。
 * 普通移动会腾出旧尾格；增长时旧尾仍占据，所以调用者应传 0。
 */
static int body_contains_except_tail(const Game *g, Point p, int allow_tail) {
    int limit = g->length - (allow_tail ? 1 : 0);
    for (int i = 0; i < limit; ++i)
        if (same_point(g->body[i], p)) return 1;
    return 0;
}

/* 判断一个已确认在地图内的格子能否放食物：必须是空地、没有障碍物且没有蛇。 */
static int available_cell(const Game *g, int x, int y) {
    Point p = {x, y};
    int i = cell_index(g, x, y);
    /* 逻辑与/或采用短路求值；没有启用障碍物数组时，不会解引用空指针。 */
    return g->terrain[i] == '.' && (!g->obstacles || !g->obstacles[i]) &&
           !body_contains_except_tail(g, p, 0);
}

/* 从蛇头出发标记当前可达的空格；墙、障碍物和蛇身都不能穿过。 */
static void reachable_cells(const Game *g, unsigned char reachable[MAX_MAP_CELLS]) {
    Point queue[MAX_MAP_CELLS];
    int front = 0, back = 0;
    memset(reachable, 0, MAX_MAP_CELLS);
    queue[back++] = g->body[0];
    reachable[cell_index(g, g->body[0].x, g->body[0].y)] = 1;
    while (front < back) {
        Point at = queue[front++];
        for (int d = 0; d < 4; ++d) {
            Point p = moved_point(at, (Direction)d);
            if (!inside(g, p.x, p.y)) continue;
            int i = cell_index(g, p.x, p.y);
            if (reachable[i] || !available_cell(g, p.x, p.y)) continue;
            reachable[i] = 1;
            queue[back++] = p;
        }
    }
}

/* 障碍物模式的每份食物都须可达，并留有至少两个可达邻格，避开单入口死角。 */
static int safe_food_cell(const Game *g, int x, int y, const unsigned char *reachable) {
    if (!available_cell(g, x, y)) return 0;
    if (!g->obstacles) return 1; /* 基础模式保留按行选择首个空格的规则。 */
    if (!reachable[cell_index(g, x, y)]) return 0;
    int exits = 0;
    for (int d = 0; d < 4; ++d) {
        Point p = moved_point((Point){x, y}, (Direction)d);
        if (inside(g, p.x, p.y) && reachable[cell_index(g, p.x, p.y)]) ++exits;
    }
    return exits >= 2;
}

/* ==================== 选做1：随机食物辅助函数开始（含共用的基础食物生成） ==================== */
static unsigned int next_random(Game *g) {
    /* 选做1：仅此处使用 rand()/srand()。标准库不能直接导出随机数内部状态，
     * 因此保存种子与调用次数。正常前进直接取数，撤销或切换游戏后才重建序列。
     */
    static unsigned int cached_seed, cached_calls;
    static int ready = 0;
    if (!ready || cached_seed != g->seed || cached_calls != g->rng_state) {
        srand(g->seed);
        for (unsigned int i = 0; i < g->rng_state; ++i) (void)rand();
        cached_seed = g->seed; cached_calls = g->rng_state; ready = 1;
    }
    unsigned int value = (unsigned int)rand();
    ++cached_calls; ++g->rng_state;
    return value;
}

/*
 * 生成一份指定类型的食物；成功返回 1，没有安全空位则返回 0，并设置为无食物。
 * 基础模式按固定次序扫描；随机模式从伪随机位置开始，循环扫描到第一个合法格子。
 * 随机模式采用随机起点再顺序查找，并非对所有空格进行等概率抽样。
 */
static int spawn_food(Game *g, FoodType type) {
    int total = g->width * g->height;
    unsigned char reachable[MAX_MAP_CELLS];
    if (g->obstacles) reachable_cells(g, reachable);
    /* 选做1：随机食物扫描分支开始。删除此分支时仍需保留下方基础扫描逻辑。 */
    if (g->random_food) {
        /* 将随机值限制到地图格子总数范围，作为一维扫描的起点。 */
        int start = (int)(next_random(g) % (unsigned int)total);
        /* 最多检查 total 个格子；即使没有空位，也能在有限次循环内退出。 */
        for (int n = 0; n < total; ++n) {
            /* 取模实现从末尾绕回开头，再用取余和整除恢复 x、y 坐标。 */
            int i = (start + n) % total, x = i % g->width, y = i / g->width;
            if (safe_food_cell(g, x, y, reachable)) {
                /* 一次性设置位置、类型及年龄；food_age 从 0 开始计算已存活的移动步数。 */
                g->food = (Point){x, y}; g->food_type = type; g->food_age = 0;
                return 1;
            }
        }
    } else {
        /* 选做1：随机食物扫描分支结束；接下来是必做的确定性食物生成。 */
        /* 按先行后列的顺序选择；启用障碍物时跳过不可达格和单入口死角。 */
        for (int y = 0; y < g->height; ++y)
            for (int x = 0; x < g->width; ++x)
                if (safe_food_cell(g, x, y, reachable)) {
                    g->food = (Point){x, y}; g->food_type = type; g->food_age = 0;
                    return 1;
                }
    }
    /* 遍历全部格子仍未成功，清除食物类型；坐标虽保留旧值，但 FOOD_NONE 表示它不再有效。 */
    g->food_type = FOOD_NONE;
    return 0;
}
/* 没有安全食物位置时结束：只有确实没有空格才算填满地图。 */
static void finish_without_food(Game *g) {
    for (int y = 0; y < g->height; ++y)
        for (int x = 0; x < g->width; ++x)
            if (available_cell(g, x, y)) {
                g->status = GAME_LOST; g->reason = END_NO_PATH;
                return;
            }
    g->status = GAME_WON; g->reason = END_FULL;
}
/* ==================== 选做1：随机食物辅助函数结束（spawn_food 仍供基础模式使用） ==================== */

/*
 * 五、地图解码。把一行紧凑写法展开到 out，例如 W1E7W1 展开为 #.......#。
 * 返回 1 表示恰好填满 width 格；未知符号、缺数字、零计数、溢出或行宽不符都返回 0。
 */
static int decode_row(const char *line, int width, char *out) {
    int x = 0;
    /* 使用无符号字符指针读取内容，保证传给 isdigit 的数值有效。 */
    const unsigned char *p = (const unsigned char *)line;
    while (*p) {
        /* 每段必须先出现 E 或 W；E 对应空地，W 对应墙。其他字符及段间空白均不接受。 */
        if (*p != 'E' && *p != 'W') return 0;
        char kind = *p++ == 'E' ? '.' : '#';
        /* 字母后必须立即跟十进制数字；此处也会拒绝负数计数。 */
        if (!isdigit(*p)) return 0;
        int count = 0;
        while (isdigit(*p)) {
            /* 逐个读取十进制位；先检查 count × 10 + digit 是否会超出 int，再执行累加。 */
            int digit = *p++ - '0';
            if (count > (INT_MAX - digit) / 10) return 0;
            count = count * 10 + digit;
        }
        /* 数量必须大于 0，而且不能超过本行剩余格数，避免写到 out 之外。 */
        if (count <= 0 || count > width - x) return 0;
        /* 将本段字符重复写入 count 次，同时推进已经展开的列数 x。 */
        for (int i = 0; i < count; ++i) out[x++] = kind;
    }
    /* 字符串结束时还要核对总长度，既拒绝超长，也拒绝少填的地图行。 */
    return x == width;
}

/*
 * 六、地图语义校验。解析成功并不代表地图有效，还要检查蛇身、方向、食物等关系。
 * 返回 0 时通过 why 写出原因；why_size 限制输出长度，防止错误信息越界。
 */
static int validate_game(const Game *g, char *why, size_t why_size) {
    int floor_count = 0;
    /* 统计真正可用的空地数；蛇的初始长度必须留出至少一个格子供食物使用。 */
    for (int i = 0; i < g->width * g->height; ++i) if (g->terrain[i] == '.') ++floor_count;
    /* 核对任务书规定的尺寸范围；load_map 已先检查尺寸，因此此时地图数组已按合法尺寸分配。 */
    if (g->width < 7 || g->width > 40 || g->height < 5 || g->height > 25) {
        snprintf(why, why_size, "map dimensions must be 7..40 by 5..25"); return 0;
    }
    /* 核对目标吃食物数及基础更新时间间隔。 */
    if (g->goal < 1 || g->goal > 50 || g->interval_ms < 100 || g->interval_ms > 1000) {
        snprintf(why, why_size, "goal or interval is out of range"); return 0;
    }
    /* 初始蛇至少三节，而且不能一开始就占满全部空地。 */
    if (g->length < 3 || g->length > floor_count - 1) {
        snprintf(why, why_size, "initial snake length is invalid"); return 0;
    }
    /* 逐节检查坐标范围、地形、是否重复及相邻关系；检查次序优先保证数组访问安全。 */
    for (int i = 0; i < g->length; ++i) {
        Point p = g->body[i];
        /* 先判断 inside，再索引 terrain；短路求值保证越界坐标不会访问地图数组。 */
        if (!inside(g, p.x, p.y) || g->terrain[cell_index(g, p.x, p.y)] != '.') {
            snprintf(why, why_size, "snake coordinate is outside floor"); return 0;
        }
        /* 与之前所有节比较，发现重复坐标立即失败；简单双循环便于阅读和修改。 */
        for (int j = 0; j < i; ++j) if (same_point(p, g->body[j])) {
            snprintf(why, why_size, "snake overlaps itself"); return 0;
        }
        /* 上下左右相邻格的曼哈顿距离为 1；对角线或跨格都会被拒绝。 */
        if (i > 0 && abs(p.x - g->body[i-1].x) + abs(p.y - g->body[i-1].y) != 1) {
            snprintf(why, why_size, "snake segments are not adjacent"); return 0;
        }
    }
    /* 由第二节沿初始方向走一步，应正好到蛇头，以确认蛇的朝向与身体排列一致。 */
    Point neck = g->body[1];
    Point facing = moved_point(neck, g->direction);
    if (!same_point(facing, g->body[0])) {
        snprintf(why, why_size, "initial direction does not point from neck to head"); return 0;
    }
    /* 初始食物也必须在地图内的空地上，并且不与蛇身重叠。 */
    if (!inside(g, g->food.x, g->food.y) || !available_cell(g, g->food.x, g->food.y)) {
        snprintf(why, why_size, "food is not on an unoccupied floor cell"); return 0;
    }
    return 1;
}

/* 地图规定的数据读取完后，只允许剩余空白；出现任何其他字符都视为多余数据。 */
static int only_whitespace(FILE *f) {
    int c;
    while ((c = fgetc(f)) != EOF) if (!isspace((unsigned char)c)) return 0;
    return 1;
}


/* 整行读取工具：兼容 LF / CRLF，拒绝超长行、NUL 和非 ASCII 数据。
 * 返回 1：读到一行；0：正常文件结束；-1：数据损坏或读取错误。
 */
static int read_text_line(FILE *f, char *line, size_t capacity) {
    size_t n = 0;
    int c, bad = 0, any = 0;
    while ((c = fgetc(f)) != EOF && c != '\n') {
        any = 1;
        if (c == 0 || c > 127 || n + 1 >= capacity) bad = 1;
        else line[n++] = (char)c;
    }
    if (ferror(f)) bad = 1;
    if (n && line[n - 1] == '\r') --n;
    line[n] = '\0';
    if (bad) return -1;
    return c == EOF && !any ? 0 : 1;
}
/* 按空白拆分整行，字段总数必须完全符合格式；原地添加字符串结束符。 */
static int read_fields(FILE *f, char *line, size_t capacity, char **fields, int expected) {
    if (read_text_line(f, line, capacity) != 1) return 0;
    char *p = line;
    int count = 0;
    while (*p) {
        while (isspace((unsigned char)*p)) ++p;
        if (!*p) break;
        if (count == expected) return 0;
        fields[count++] = p;
        while (*p && !isspace((unsigned char)*p)) ++p;
        if (*p) *p++ = '\0';
    }
    return count == expected;
}
/* 检查整个字段、errno 和取值范围，不能让溢出或“12abc”通过。 */
static int parse_int(const char *text, int low, int high, int *value) {
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (end == text || *end || errno == ERANGE || n < low || n > high) return 0;
    *value = (int)n;
    return 1;
}
/* 种子和指纹为无符号整数，显式拒绝负号并检查 UINT_MAX。 */
static int parse_uint(const char *text, unsigned int *value) {
    char *end;
    if (!isdigit((unsigned char)*text)) return 0;
    errno = 0;
    unsigned long n = strtoul(text, &end, 10);
    if (*end || errno == ERANGE || n > UINT_MAX) return 0;
    *value = (unsigned int)n;
    return 1;
}

/*
 * 七、加载地图。逐行读取固定格式，全部解析和校验成功后才允许进入游戏。
 * 统一的 fail 标签负责关文件和释放内存，避免每个错误分支重复写清理代码。
 * 缓冲区足以容纳最大合法蛇身的全部坐标；严格核对每行字段数量和整数范围。
 */
static int load_map(const char *path, Game *g, char *why, size_t why_size) {
    FILE *f = fopen(path, "rb");
    char line[MAP_LINE_CAP], *fields[MAX_MAP_CELLS * 2];
    int width, height, goal, interval, length;
    memset(g, 0, sizeof(*g));
    if (!f) { snprintf(why, why_size, "%s: %s", path, strerror(errno)); return 0; }
    if (!read_fields(f, line, sizeof line, fields, 2) ||
        strcmp(fields[0], "SNAKE") || strcmp(fields[1], "1")) {
        snprintf(why, why_size, "%s: expected exactly 'SNAKE 1'", path); goto fail;
    }
    if (!read_fields(f, line, sizeof line, fields, 4) ||
        !parse_int(fields[0], 7, 40, &width) || !parse_int(fields[1], 5, 25, &height) ||
        !parse_int(fields[2], 1, 50, &goal) || !parse_int(fields[3], 100, 1000, &interval)) {
        snprintf(why, why_size, "%s: invalid size/configuration fields or range", path); goto fail;
    }
    g->width = width; g->height = height; g->goal = goal; g->interval_ms = interval;
    if (!read_fields(f, line, sizeof line, fields, 2) ||
        !parse_int(fields[0], 3, width * height - 1, &length) || strlen(fields[1]) != 1) {
        snprintf(why, why_size, "%s: invalid length/direction fields", path); goto fail;
    }
    int ok;
    g->direction = direction_from_char(fields[1][0], &ok);
    if (!ok) { snprintf(why, why_size, "%s: unknown direction", path); goto fail; }
    g->length = g->initial_length = length;
    /* 两块内存各自拥有所有权；任意步骤失败都统一清理。 */
    g->terrain = (char *)malloc((size_t)width * (size_t)height);
    g->body = (Point *)malloc((size_t)length * sizeof(Point));
    if (!g->terrain || !g->body) { snprintf(why, why_size, "%s: out of memory", path); goto fail; }
    if (!read_fields(f, line, sizeof line, fields, length * 2)) {
        snprintf(why, why_size, "%s: wrong snake coordinate count or oversized line", path); goto fail;
    }
    for (int i = 0; i < length; ++i) {
        if (!parse_int(fields[2 * i], 0, width - 1, &g->body[i].x) ||
            !parse_int(fields[2 * i + 1], 0, height - 1, &g->body[i].y)) {
            snprintf(why, why_size, "%s: invalid snake coordinate %d", path, i + 1); goto fail;
        }
    }
    if (!read_fields(f, line, sizeof line, fields, 2) ||
        !parse_int(fields[0], 0, width - 1, &g->food.x) ||
        !parse_int(fields[1], 0, height - 1, &g->food.y)) {
        snprintf(why, why_size, "%s: invalid food coordinate fields", path); goto fail;
    }
    g->food_type = FOOD_NORMAL;
    for (int y = 0; y < height; ++y) {
        if (read_text_line(f, line, sizeof line) != 1 ||
            !decode_row(line, width, g->terrain + y * width)) {
            snprintf(why, why_size, "%s: invalid or missing RLE row %d", path, y + 1); goto fail;
        }
    }
    if (!only_whitespace(f) || ferror(f)) {
        snprintf(why, why_size, "%s: extra data or read error after terrain", path); goto fail;
    }
    fclose(f); f = NULL;
    g->status = GAME_RUNNING; g->seed = 1;
    if (!validate_game(g, why, why_size)) {
        char detail[256]; snprintf(detail, sizeof detail, "%s", why);
        snprintf(why, why_size, "%s: %s", path, detail);
        free_game(g); return 0;
    }
    return 1;
fail:
    fclose(f); free_game(g); return 0;
}

/* ==================== 选做4：固定障碍物初始化开始 ==================== */
/* 判断 p 是否与食物四邻相接；紧贴食物的格子不放障碍，保证食物至少留有进入通道。 */
static int adjacent_to_food(const Game *g, Point p) {
    for (int d = 0; d < 4; ++d)
        if (same_point(moved_point(p, (Direction)d), g->food)) return 1;
    return 0;
}

/* 共用可达性检查，不另行分配内存；供开局放置障碍物时使用。 */
static int food_reachable(const Game *g) {
    unsigned char reachable[MAX_MAP_CELLS];
    reachable_cells(g, reachable);
    return inside(g, g->food.x, g->food.y) &&
           reachable[cell_index(g, g->food.x, g->food.y)];
}

/* 在现有地图内放三个固定障碍物，不修改原始地形文件；成功放满三个返回 1。 */
static int setup_obstacles(Game *g) {
    int total = g->width * g->height, placed = 0;
    /* 释放旧障碍物记录后重新分配，并用 calloc 全部清零，表示初始均无障碍。 */
    free(g->obstacles); g->obstacles = (unsigned char *)calloc((size_t)total, 1);
    if (!g->obstacles) return 0;
    /* 按行扫描内部空地，固定放置顺序，避开蛇身、初始食物及其四邻；重开时位置相同。 */
    /* 只扫描内部格子，且 placed 达到 3 就停止，保证位置固定、循环有限。 */
    for (int y = 1; y < g->height - 1 && placed < 3; ++y)
        for (int x = 1; x < g->width - 1 && placed < 3; ++x) {
            int i = cell_index(g, x, y); Point p = {x, y};
            /* 候选格必须是空地、不含初始食物及其邻格、且不含蛇身。 */
            if (g->terrain[i] == '.' && !same_point(p, g->food) &&
                !adjacent_to_food(g, p) && !body_contains_except_tail(g, p, 0)) {
                g->obstacles[i] = 1;
                /* 试放后验证食物仍可达；会堵死路的格子退回，继续向后扫描。 */
                if (food_reachable(g)) ++placed;
                else g->obstacles[i] = 0;
            }
        }
    /* 安全空位不足三个时返回失败，调用方会提示并清理本局。 */
    return placed == 3;
}
/* ==================== 选做4：固定障碍物初始化结束 ==================== */

/*
 * 选做6：操作记录动态数组与文件读写开始。
 * 追加一条转向记录；空间不足时把容量翻倍，首次分配 32 条。
 */
static int push_turn(TurnList *list, int step, Direction d) {
    if (list->count == list->capacity) {
        int cap = list->capacity ? list->capacity * 2 : 32;
        /* 用临时指针接收 realloc：失败时旧地址仍然有效，不能直接覆盖 list->items。 */
        TurnRecord *p = (TurnRecord *)realloc(list->items, (size_t)cap * sizeof(*p));
        if (!p) return 0;
        list->items = p; list->capacity = cap;
    }
    /* 写入步号和方向后增加数量；返回 1 表示记录成功。 */
    list->items[list->count++] = (TurnRecord){step, d}; return 1;
}


/* 选做6：回放初始化参数开始。模式位只表达开关，固定障碍由同一函数重建。 */
static unsigned int mode_flags(const Game *g) {
    return (g->random_food ? 1u : 0u) | (g->acceleration ? 2u : 0u) |
           (g->special_food ? 4u : 0u) | (g->obstacle_mode ? 8u : 0u) |
           (g->auto_mode ? 16u : 0u) | (g->undo_mode ? 32u : 0u);
}
static void restore_modes(Game *g, unsigned int flags) {
    g->random_food = (flags & 1u) != 0; g->acceleration = (flags & 2u) != 0;
    g->special_food = (flags & 4u) != 0; g->obstacle_mode = (flags & 8u) != 0;
    g->auto_mode = (flags & 16u) != 0; g->undo_mode = (flags & 32u) != 0;
}
/* 非加密指纹：逐字段混合，不读取结构体的填充字节，用于识别地图变更。 */
static unsigned int hash_number(unsigned int hash, unsigned int value) {
    for (int i = 0; i < 4; ++i) {
        hash = (hash ^ (value & 255u)) * 16777619u;
        value >>= 8;
    }
    return hash;
}
static unsigned int map_signature(const Game *g) {
    unsigned int h = 2166136261u;
    h = hash_number(h, (unsigned int)g->width); h = hash_number(h, (unsigned int)g->height);
    h = hash_number(h, (unsigned int)g->goal); h = hash_number(h, (unsigned int)g->interval_ms);
    h = hash_number(h, (unsigned int)g->length); h = hash_number(h, (unsigned int)g->direction);
    h = hash_number(h, (unsigned int)g->food.x); h = hash_number(h, (unsigned int)g->food.y);
    for (int i = 0; i < g->width * g->height; ++i) {
        h = hash_number(h, (unsigned char)g->terrain[i]);
        h = hash_number(h, g->obstacles ? g->obstacles[i] : 0u);
    }
    for (int i = 0; i < g->length; ++i) {
        h = hash_number(h, (unsigned int)g->body[i].x);
        h = hash_number(h, (unsigned int)g->body[i].y);
    }
    return h;
}
/* 在第一步之前记录初始参数；结束统计由 save_replay 填写。 */
static void init_record(TurnList *list, const Game *g) {
    list->info.seed = g->seed;
    list->info.modes = mode_flags(g);
    list->info.map_hash = map_signature(g);
}
/* 选做6：回放初始化参数结束。 */

/*
 * 把当前转向数组覆盖保存到本地回放文件，供下次菜单中的回放入口读取。
 * 版本 2 保存 SEED、MODES、MAP、RESULT、TURNS，再逐行保存“步号 方向”。
 * RESULT 含分数、蛇长、步数、状态、原因、吃食物数、随机取数次数，支持主动退出。
 */
static void save_replay(const TurnList *list, const Game *g) {
    /* 内存不足不是可确定重演的游戏事件，不以残缺记录覆盖上一局回放。 */
    if (g->reason == END_MEMORY) { puts("Replay not saved: allocation failure is not reproducible."); return; }
    FILE *f = fopen(REPLAY_PATH, "w");
    if (!f) { puts("Could not write replay file."); return; }
    fprintf(f, "SNAKE_REPLAY 2\nSEED %u\nMODES %u\nMAP %u\n",
            list->info.seed, list->info.modes, list->info.map_hash);
    fprintf(f, "RESULT %d %d %d %d %d %d %u\nTURNS %d\n", g->score, g->length,
            g->steps, (int)g->status, (int)g->reason, g->normal_eaten + g->special_eaten,
            g->rng_state, list->count);
    for (int i = 0; i < list->count; ++i)
        fprintf(f, "%d %c\n", list->items[i].step, direction_char(list->items[i].direction));
    int bad = ferror(f);
    if (fclose(f) != 0) bad = 1;
    if (bad) puts("Replay write failed; file may be incomplete.");
}

/*
 * 读取操作记录；先清空输出结构，再验证文件头和各条方向记录。
 * 任一记录解析失败，就释放已读取的数组、关闭文件并返回 0。
 */
static int load_replay(TurnList *list) {
    FILE *f = fopen(REPLAY_PATH, "rb");
    char line[256], *fields[8];
    int status, reason, count;
    memset(list, 0, sizeof(*list));
    if (!f) return 0;
    if (!read_fields(f, line, sizeof line, fields, 2) ||
        strcmp(fields[0], "SNAKE_REPLAY") || strcmp(fields[1], "2")) goto fail;
    if (!read_fields(f, line, sizeof line, fields, 2) || strcmp(fields[0], "SEED") ||
        !parse_uint(fields[1], &list->info.seed)) goto fail;
    if (!read_fields(f, line, sizeof line, fields, 2) || strcmp(fields[0], "MODES") ||
        !parse_uint(fields[1], &list->info.modes) || list->info.modes > 63u) goto fail;
    if (!read_fields(f, line, sizeof line, fields, 2) || strcmp(fields[0], "MAP") ||
        !parse_uint(fields[1], &list->info.map_hash)) goto fail;
    if (!read_fields(f, line, sizeof line, fields, 8) || strcmp(fields[0], "RESULT") ||
        !parse_int(fields[1], 0, 1000, &list->info.score) ||
        !parse_int(fields[2], 3, MAX_MAP_CELLS, &list->info.length) ||
        !parse_int(fields[3], 0, MAX_GAME_STEPS, &list->info.steps) ||
        !parse_int(fields[4], GAME_WON, GAME_QUIT, &status) ||
        !parse_int(fields[5], END_WALL, END_LIMIT, &reason) || reason == END_MEMORY ||
        !parse_int(fields[6], 0, 50, &list->info.eaten) ||
        !parse_uint(fields[7], &list->info.rng_calls) ||
        list->info.rng_calls > (unsigned int)list->info.steps) goto fail;
    list->info.status = (GameStatus)status; list->info.reason = (EndReason)reason;
    if (!read_fields(f, line, sizeof line, fields, 2) || strcmp(fields[0], "TURNS") ||
        !parse_int(fields[1], 0, list->info.steps, &count)) goto fail;
    for (int i = 0; i < count; ++i) {
        int step, ok;
        if (!read_fields(f, line, sizeof line, fields, 2) ||
            !parse_int(fields[0], 1, list->info.steps, &step) || strlen(fields[1]) != 1 ||
            (i && step <= list->items[i - 1].step)) goto fail;
        Direction d = direction_from_char(fields[1][0], &ok);
        if (!ok || !push_turn(list, step, d)) goto fail;
    }
    if (!only_whitespace(f) || ferror(f)) goto fail;
    fclose(f); return 1;
fail:
    free(list->items); memset(list, 0, sizeof(*list)); fclose(f); return 0;
}

/*
 * 选做6：操作记录动态数组与文件读写结束。
 * 选做8：历史快照入栈、出栈及释放开始。
 * 释放历史时先逐个释放深拷贝的蛇身，再释放快照数组本身。
 */
static void free_history(History *h) {
    for (int i = 0; i < h->count; ++i) free(h->items[i].body);
    free(h->items); memset(h, 0, sizeof(*h));
}

/*
 * 推进一步之前保存当前状态；此函数只存快照，不移动蛇。
 * 栈满时增长容量，达到上限则丢弃最早状态，保留较新的撤销记录。
 */
static int save_snapshot(History *h, const Game *g) {
    Snapshot snapshot;
    memset(&snapshot, 0, sizeof snapshot);
    /* 先准备独立蛇身副本，分配失败不应丢弃已有历史。 */
    snapshot.body = (Point *)malloc((size_t)g->length * sizeof(Point));
    if (!snapshot.body) return 0;
    memcpy(snapshot.body, g->body, (size_t)g->length * sizeof(Point));
    if (h->count == h->capacity && h->capacity < MAX_HISTORY) {
        int cap = h->capacity ? h->capacity * 2 : 16;
        if (cap > MAX_HISTORY) cap = MAX_HISTORY;
        Snapshot *items = (Snapshot *)realloc(h->items, (size_t)cap * sizeof(*items));
        if (!items) { free(snapshot.body); return 0; }
        h->items = items; h->capacity = cap;
    }
    if (h->count == MAX_HISTORY) {
        free(h->items[0].body);
        memmove(h->items, h->items + 1, (size_t)(h->count - 1) * sizeof(*h->items));
        --h->count;
    }
    snapshot.length = g->length; snapshot.direction = g->direction;
    snapshot.food = g->food; snapshot.food_type = g->food_type; snapshot.food_age = g->food_age;
    snapshot.normal_eaten = g->normal_eaten; snapshot.special_eaten = g->special_eaten;
    snapshot.score = g->score; snapshot.steps = g->steps; snapshot.status = g->status;
    snapshot.reason = g->reason; snapshot.rng_state = g->rng_state;
    h->items[h->count++] = snapshot;
    return 1;
}

/* 撤销最近一步：取栈顶快照，恢复游戏状态，最后释放已消费的快照副本。 */
static int undo_step(History *h, Game *g) {
    if (!h->count) return 0;
    Snapshot *snapshot = &h->items[h->count - 1];
    Point *body = (Point *)realloc(g->body, (size_t)snapshot->length * sizeof(Point));
    /* -1 区分分配失败与空栈；失败时游戏状态与历史保持不变。 */
    if (!body) return -1;
    g->body = body; memcpy(g->body, snapshot->body, (size_t)snapshot->length * sizeof(Point));
    g->length = snapshot->length; g->direction = snapshot->direction;
    g->food = snapshot->food; g->food_type = snapshot->food_type; g->food_age = snapshot->food_age;
    g->normal_eaten = snapshot->normal_eaten; g->special_eaten = snapshot->special_eaten;
    g->score = snapshot->score; g->steps = snapshot->steps; g->status = snapshot->status;
    g->reason = snapshot->reason; g->rng_state = snapshot->rng_state;
    free(snapshot->body); --h->count;
    return 1;
}

/* 选做8：历史快照入栈、出栈及释放结束。 */
/* ==================== 必做：单步更新开始（其中穿插选做3、4、6、8的独立标记） ==================== */
/*
 * 八、核心更新函数。仅在 GAME_RUNNING 状态推进一次，与绘图和按键读取分离。
 * has_turn 指明 requested 是否有效；history 和 record 可传 NULL 关闭相应辅助行为。
 * 每次有效调用先保存历史、决定方向、计步及碰撞，再移动或增长并更新食物。
 * 返回 1 表示完成了移动（也可能获胜），返回 0 表示未推进或发生失败，应结合 status 判断。
 */
static int step_game(Game *g, int has_turn, Direction requested, History *history, TurnList *record) {
    if (g->status != GAME_RUNNING) return 0;
    if (g->steps >= MAX_GAME_STEPS) { g->status = GAME_LOST; g->reason = END_LIMIT; return 0; }
    /* 选做8：推进前保存完整快照开始。 */
    if (history && !save_snapshot(history, g)) { g->status = GAME_LOST; g->reason = END_MEMORY; return 0; }
    /* 选做8：保存快照结束。 */
    Direction next_direction = g->direction;
    if (has_turn && !is_opposite(g->direction, requested)) next_direction = requested;
    /* 选做6：仅记录真正采用的转向，反向和同方向不产生伪记录开始。 */
    if (record && next_direction != g->direction && !push_turn(record, g->steps + 1, next_direction)) {
        g->status = GAME_LOST; g->reason = END_MEMORY; return 0;
    }
    /* 选做6：转向记录结束。碰撞也保留本步方向并增加步数。 */
    g->direction = next_direction;
    ++g->steps;
    Point next = moved_point(g->body[0], g->direction);
    int eating = g->food_type != FOOD_NONE && same_point(next, g->food);
    EndReason collision = END_NONE;
    /* 先检查边界，再计算地形下标；不增长时允许进入本步腾空的旧尾。 */
    if (!inside(g, next.x, next.y)) collision = END_BOUNDARY;
    else if (g->terrain[cell_index(g, next.x, next.y)] == '#') collision = END_WALL;
    /* 选做4：额外障碍物碰撞开始。 */
    else if (g->obstacles && g->obstacles[cell_index(g, next.x, next.y)]) collision = END_OBSTACLE;
    /* 选做4：障碍物碰撞结束。 */
    else if (body_contains_except_tail(g, next, !eating)) collision = END_BODY;
    if (collision != END_NONE) { g->status = GAME_LOST; g->reason = collision; return 0; }
    if (eating) {
        Point *larger = (Point *)realloc(g->body, (size_t)(g->length + 1) * sizeof(Point));
        if (!larger) { g->status = GAME_LOST; g->reason = END_MEMORY; return 0; }
        g->body = larger;
        memmove(g->body + 1, g->body, (size_t)g->length * sizeof(Point));
        g->body[0] = next; ++g->length;
        /* 选做3：特殊计分开始。两类食物均增长一节，计入相同的目标食物数。 */
        if (g->food_type == FOOD_SPECIAL) { ++g->special_eaten; g->score += 20; }
        else { ++g->normal_eaten; g->score += 10; }
        /* 选做3：特殊计分结束。优先判定目标，获胜后清除食物。 */
        int eaten = g->normal_eaten + g->special_eaten;
        if (eaten >= g->goal) {
            g->status = GAME_WON; g->reason = END_GOAL; g->food_type = FOOD_NONE; return 1;
        }
        /* 选做3：特殊食物生成开始。启用后交替生成普通、特殊食物；
         * 第一次吃普通食物后即可出现特殊食物，因此原图目标为 3 也能体验。
         */
        FoodType type = g->special_food && eaten % 2 == 1 ? FOOD_SPECIAL : FOOD_NORMAL;
        if (!spawn_food(g, type)) finish_without_food(g);
        /* 选做3：生成结束；spawn_food 同时保留选做1随机／基础确定性规则。 */
    } else {
        memmove(g->body + 1, g->body, (size_t)(g->length - 1) * sizeof(Point));
        g->body[0] = next;
        /* 选做3：特殊食物过期开始。仅实际移动消耗寿命，暂停和等待均不消耗。 */
        if (g->food_type == FOOD_SPECIAL && ++g->food_age >= SPECIAL_LIFE) {
            if (!spawn_food(g, FOOD_NORMAL)) finish_without_food(g);
        }
        /* 选做3：过期结束。 */
    }
    return 1;
}
/* ==================== 必做：单步更新结束 ==================== */

/* ==================== 选做7：BFS 自动寻路辅助函数开始 ==================== */
/*
 * 九、自动寻路。用广度优先搜索寻找蛇头到食物的最短格子路径，仅支持上下左右。
 * 队列保存坐标，动态二维数组保存访问标记和前驱位置。
 * 返回 1 并写入第一步方向；0 表示不可达，-1 表示内存不足。
 */
static int bfs_direction(const Game *g, Direction *result) {
    int width = g->width, height = g->height;
    Point *queue = (Point *)malloc((size_t)width * (size_t)height * sizeof(Point));
    /* 动态二维数组直接按 [y][x] 保存访问状态与前驱坐标。 */
    unsigned char (*visited)[width] = calloc((size_t)height, sizeof(*visited));
    Point (*previous)[width] = malloc((size_t)height * sizeof(*previous));
    if (!queue || !visited || !previous) { free(queue); free(visited); free(previous); return -1; }
    Point start = g->body[0], target = g->food;
    int front = 0, back = 0;
    if (g->food_type == FOOD_NONE || !inside(g, target.x, target.y)) {
        free(queue); free(visited); free(previous); return 0;
    }
    queue[back++] = start; visited[start.y][start.x] = 1;
    while (front < back && !visited[target.y][target.x]) {
        Point at = queue[front++];
        for (int d = 0; d < 4; ++d) {
            Point p = moved_point(at, (Direction)d);
            if (!inside(g, p.x, p.y) || visited[p.y][p.x]) continue;
            int index = cell_index(g, p.x, p.y);
            if (g->terrain[index] == '#' || (g->obstacles && g->obstacles[index]) ||
                body_contains_except_tail(g, p, 0)) continue;
            /* 当前蛇尾也阻挡搜索，不使用“将来可能腾空”的假设。 */
            visited[p.y][p.x] = 1; previous[p.y][p.x] = at; queue[back++] = p;
        }
    }
    if (!visited[target.y][target.x] || same_point(target, start)) {
        free(queue); free(visited); free(previous); return 0;
    }
    /* BFS 首次到达即为最短路径；沿前驱回退到紧接蛇头的第一格。 */
    Point first = target;
    while (!same_point(previous[first.y][first.x], start)) first = previous[first.y][first.x];
    for (int d = 0; d < 4; ++d)
        if (same_point(first, moved_point(start, (Direction)d))) { *result = (Direction)d; break; }
    free(queue); free(visited); free(previous);
    return 1; /* 1：找到路径；0：不可达；-1：分配失败。 */
}
/* ==================== 选做7：BFS 自动寻路辅助函数结束 ==================== */

/* ==================== 选做5：排行榜读写与显示开始 ==================== */
/* 十、排行榜。qsort 使用比较函数决定排序，负值表示 a 应排在 b 之前。 */
static int score_compare(const void *a, const void *b) {
    const ScoreEntry *x = (const ScoreEntry *)a, *y = (const ScoreEntry *)b;
    /* 不用相减作比较，避免外部数据导致有符号整数溢出。 */
    if (x->score != y->score) return x->score < y->score ? 1 : -1;
    if (x->eaten != y->eaten) return x->eaten < y->eaten ? 1 : -1;
    return (x->steps > y->steps) - (x->steps < y->steps);
}
/* 读取最多五条历史成绩。文件不存在或无法打开时返回 0，菜单仍能正常显示。 */
static int load_scores(ScoreEntry entries[MAX_SCORES]) {
    FILE *f = fopen(SCORE_PATH, "rb");
    char line[128], *fields[3];
    int n = 0;
    if (!f) return 0; /* 首次运行没有成绩文件属于正常情况。 */
    while (1) {
        int c = fgetc(f);
        if (c == EOF) break;
        ungetc(c, f);
        ScoreEntry entry;
        if (n == MAX_SCORES || !read_fields(f, line, sizeof line, fields, 3) ||
            !parse_int(fields[0], 0, 1000, &entry.score) ||
            !parse_int(fields[1], 0, 50, &entry.eaten) ||
            !parse_int(fields[2], 0, MAX_GAME_STEPS, &entry.steps)) {
            puts("Invalid score file; ignoring old records."); n = 0; break;
        }
        entries[n++] = entry;
    }
    if (ferror(f)) { puts("Could not read score file."); n = 0; }
    fclose(f); qsort(entries, (size_t)n, sizeof(*entries), score_compare);
    return n;
}
/* 游戏结束后读取旧榜、追加本局、统一排序，再只保留前五条。 */
static void save_score(const Game *g) {
    ScoreEntry entries[MAX_SCORES + 1];
    int n = load_scores(entries);
    entries[n++] = (ScoreEntry){g->score, g->normal_eaten + g->special_eaten, g->steps};
    qsort(entries, (size_t)n, sizeof(*entries), score_compare);
    if (n > MAX_SCORES) n = MAX_SCORES;
    FILE *f = fopen(SCORE_PATH, "w");
    if (!f) { puts("Could not update score table."); return; }
    for (int i = 0; i < n; ++i) fprintf(f, "%d %d %d\n", entries[i].score, entries[i].eaten, entries[i].steps);
    int bad = ferror(f);
    if (fclose(f) != 0) bad = 1;
    if (bad) puts("Score write failed; file may be incomplete.");
}
/* 在菜单中显示排行榜；没有有效记录时显示占位提示，不访问未初始化的数组内容。 */
static void show_scores(void) {
    ScoreEntry e[MAX_SCORES]; int n=load_scores(e);
    puts("High scores (score / food / steps):");
    if(!n) puts("  (no records yet)");
    for(int i=0;i<n;++i) printf("  %d. %d / %d / %d\n",i+1,e[i].score,e[i].eaten,e[i].steps);
}
/* ==================== 选做5：排行榜读写与显示结束 ==================== */

/* ==================== 选做6：读取记录并模拟回放开始 ==================== */
/*
 * 十一、回放入口。从相同地图初态开始，按记录的步号向核心更新函数重送方向。
 * 此版本在内存中运行，不逐帧显示地图，也不等待真实时间；最后仅打印计算结果。
 * 重建种子与模式，严格推进原局步数，最后逐项比较保存的原局统计与结束状态。
 */
static int replay_game(const char *path) {
    Game g; char why[256]; TurnList turns;
    if (!load_map(path, &g, why, sizeof why)) { printf("Replay cannot load map: %s\n", why); return 0; }
    if (!load_replay(&turns)) {
        puts("Replay missing, invalid, unsupported (version 2 required), or out of memory."); free_game(&g); return 0;
    }
    ReplayInfo *info = &turns.info;
    restore_modes(&g, info->modes); g.seed = info->seed; g.rng_state = 0;
    int valid = 1, ti = 0;
    if (g.obstacle_mode && !setup_obstacles(&g)) { puts("Replay obstacle initialization failed."); valid = 0; }
    if (valid && (map_signature(&g) != info->map_hash || info->length != g.initial_length + info->eaten)) {
        puts("Replay map or initial parameters do not match."); valid = 0;
    }
    /* 严格只推进原局已有步数；无转向记录的主动退出也能正确恢复。 */
    while (valid && g.steps < info->steps && g.status == GAME_RUNNING) {
        int has = ti < turns.count && turns.items[ti].step == g.steps + 1;
        Direction d = has ? turns.items[ti++].direction : g.direction;
        if (has && (d == g.direction || is_opposite(g.direction, d))) { valid = 0; break; }
        step_game(&g, has, d, NULL, NULL);
    }
    /* 主动退出、BFS 无路不会多移动一格，按元数据并核实实际条件恢复。 */
    if (valid && g.status == GAME_RUNNING && g.steps == info->steps) {
        if (info->status == GAME_QUIT && info->reason == END_QUIT) { g.status = GAME_QUIT; g.reason = END_QUIT; }
        else if (info->reason == END_NO_PATH && g.auto_mode) {
            Direction d;
            if (bfs_direction(&g, &d) == 0) { g.status = GAME_LOST; g.reason = END_NO_PATH; }
        } else if (info->reason == END_LIMIT && g.steps == MAX_GAME_STEPS) {
            g.status = GAME_LOST; g.reason = END_LIMIT;
        }
    }
    valid = valid && ti == turns.count && g.score == info->score && g.length == info->length &&
            g.steps == info->steps && g.status == info->status && g.reason == info->reason &&
            g.normal_eaten + g.special_eaten == info->eaten && g.rng_state == info->rng_calls;
    printf("Replay %s: score %d/%d, length %d/%d, steps %d/%d, status %d/%d.\n",
           valid ? "verified" : "MISMATCH", g.score, info->score, g.length, info->length,
           g.steps, info->steps, (int)g.status, (int)info->status);
    free(turns.items); free_game(&g);
    return valid;
}
/* ==================== 选做6：读取记录并模拟回放结束 ==================== */

/* ==================== 必做：平台适配开始（即时输入、等待和清屏） ==================== */
/* 十二、平台适配。Windows 的 conio 接口无需关闭行缓冲；其他系统要临时切换终端模式。 */
#ifndef _WIN32
/* 保存启动时的终端配置，以便本局结束或程序退出时恢复用户的正常输入环境。 */
static struct termios saved_terminal;
static int terminal_changed;
/* 只在成功修改过终端时恢复设置；此函数既由正常退出流程调用，也注册为进程退出清理。 */
static void restore_terminal(void) { if(terminal_changed) tcsetattr(STDIN_FILENO,TCSANOW,&saved_terminal); }
/* 关闭终端规范输入和回显，让按键无需回车即可读取；若不是终端或读取配置失败就返回。 */
static void enable_terminal(void) {
    struct termios t; if(tcgetattr(STDIN_FILENO,&saved_terminal)!=0)return;
    /* ICANON 控制按行输入，ECHO 控制回显；VMIN、VTIME 为 0 使 read 不强制等待字符。 */
    t=saved_terminal; t.c_lflag &= (tcflag_t)~(ICANON|ECHO); t.c_cc[VMIN]=0; t.c_cc[VTIME]=0;
    /* 设置成功后再标记并注册清理；失败时不把终端视为已修改。 */
    if(tcsetattr(STDIN_FILENO,TCSANOW,&t)==0){terminal_changed=1;atexit(restore_terminal);}
}
#endif
/* 平台单调时钟与按键等待；主循环负责固定截止时间，输入到达不等于允许移动。 */
static unsigned long long now_ms(void) {
#ifdef _WIN32
    /* 高精度单调计时，不依赖系统日期，也不要求新版本 Windows 头文件宏。 */
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (unsigned long long)(counter.QuadPart / frequency.QuadPart) * 1000u +
           (unsigned long long)(counter.QuadPart % frequency.QuadPart) * 1000u /
           (unsigned long long)frequency.QuadPart;
#else
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (unsigned long long)time.tv_sec * 1000u + (unsigned long long)time.tv_nsec / 1000000u;
#endif
}
static int read_key_wait(int ms) {
#ifdef _WIN32
    unsigned long long deadline = now_ms() + (unsigned int)ms;
    do {
        if (_kbhit()) {
            int c = _getch();
            /* 扩展键有两个字节，一起丢弃，不把第二字节当作普通按键。 */
            if (c == 0 || c == 224) { (void)_getch(); return -1; }
            return c;
        }
        if (now_ms() >= deadline) return -1;
        Sleep(1);
    } while (1);
#else
    fd_set set; struct timeval timeout;
    FD_ZERO(&set); FD_SET(STDIN_FILENO, &set);
    timeout.tv_sec = ms / 1000; timeout.tv_usec = (ms % 1000) * 1000;
    if (select(STDIN_FILENO + 1, &set, NULL, NULL, &timeout) > 0) {
        unsigned char c;
        return read(STDIN_FILENO, &c, 1) == 1 ? c : -1;
    }
    return -1; /* 超时或中断后，主循环重新检查截止时间，绝不提前移动。 */
#endif
}

/* 清空画面并回到左上角；所有终端刷新都通过这个统一入口进行。 */
static void clear_screen(void) {
#ifdef _WIN32
    /* Windows 调用控制台 cls 命令；它只负责显示，不参与游戏状态计算。 */
    system("cls");
#else
    /* 其他终端输出 ANSI 控制序列：先清屏，再把光标移动到起始位置。 */
    fputs("\033[2J\033[H",stdout);
#endif
}
/* ==================== 必做：平台适配结束 ==================== */

/* 十三、计算本步显示和等待所用的间隔。基础模式直接使用地图配置值。 */
static int current_interval(const Game *g) {
    int interval=g->interval_ms;
    /* 选做2：逐步加速开始。每吃到两份食物缩短 20 毫秒，间隔最低为 100 毫秒。 */
    if(g->acceleration) {
        /* 普通和特殊食物都计入加速份数；整数除以 2 表示每两份食物只增加一档速度。 */
        int reduction=((g->normal_eaten+g->special_eaten)/2)*20;
        /* 间隔越小移动越快；下限设为 100 毫秒，避免后续一直减小。 */
        interval-=reduction; if(interval<100)interval=100;
    }
    /* 选做2：逐步加速结束；返回值只供界面及等待使用，不改写基础 interval_ms。 */
    return interval;
}

/* 十四、绘制地图。仅从 Game 读取数据，将实体覆盖显示到地形上，不修改地图数组。 */
static void draw_game(const Game *g) {
    clear_screen();
    /* 从上到下逐行绘制，每行从左到右；一格输出一个 ASCII 字符。 */
    for(int y=0;y<g->height;++y){
        for(int x=0;x<g->width;++x){
            /* 先取底层地形字符，再依次叠加障碍物、食物、蛇身，后绘制的对象优先显示。 */
            Point p={x,y}; int i=cell_index(g,x,y); char ch=g->terrain[i];
            /* 选做4：障碍物显示开始，用 X 区别于墙壁 #。 */
            if(g->obstacles&&g->obstacles[i])ch='X';
            /*
             * 选做4：障碍物显示结束。
             * 选做3：特殊食物显示开始，特殊食物为 $，普通食物仍为 *。
             */
            if(g->food_type!=FOOD_NONE&&same_point(g->food,p))ch=g->food_type==FOOD_SPECIAL?'$':'*';
            /*
             * 选做3：特殊食物显示结束。
             * 由尾到头检查各节，蛇头最终显示为 H，其余为 o；绘图不会改变蛇身状态。
             */
            for(int b=g->length-1;b>=0;--b)if(same_point(g->body[b],p))ch=(b==0?'H':'o');
            putchar(ch);
        }
        /* 一行格子输出完后换行；地图尺寸决定总输出行数。 */
        putchar('\n');
    }
    /*
     * 显示分数、基础目标分数、吃食物数／目标食物数、蛇长、步数及间隔。
     * 特殊模式的分数不等于食物数乘十，因此明确显示食物目标，避免误导。
     */
    printf("Score: %d   Base target: %d   Food: %d / %d   Length: %d   Steps: %d   Speed: %d ms\n",g->score,g->goal*10,g->normal_eaten+g->special_eaten,g->goal,g->length,g->steps,current_interval(g));
    /* 显示操作提示及暂停状态；Q 结束本局，U 仅在启用撤销模式后有作用。 */
    /* 使用状态表，使最后一帧也能正确显示胜利、失败或主动退出。 */
    static const char *statuses[] = {"running", "paused", "won", "lost", "quit"};
    printf("Controls: W/A/S/D turn, P pause, U undo, Q end | status: %s\n",statuses[g->status]);
}

/*
 * 十五、结算显示。根据最终状态选择胜利、主动退出或失败，再输出本局统计。
 * 分别显示碰撞对象、胜利条件、主动退出、无路可达或内存不足。
 */
static void settle_screen(const Game *g) {
    static const char *reasons[] = {
        "none", "wall collision", "out of bounds", "body collision", "obstacle collision",
        "food goal reached", "board filled", "player quit", "food unreachable (BFS)",
        "out of memory", "step limit reached"
    };
    printf("\nGame %s. Reason: %s. Score: %d; food: %d; steps: %d.\n",
           g->status == GAME_WON ? "won" : g->status == GAME_QUIT ? "ended" : "over",
           reasons[g->reason], g->score, g->normal_eaten + g->special_eaten, g->steps);
}

/*
 * 十六、选做模式选择入口。先读一整行，再逐字符启用开关；可一次输入多个字母组合。
 * 此处属于菜单输入，允许回车确认；实时游戏内的转向不使用 fgets。
 * 直接回车时所有开关保持加载后的 0，因此进入基础模式。
 */
static int offer_optional_modes(Game *g) {
    char line[128];
    puts("Optional modes (Enter = basic mode; combine letters if needed):");
    puts("R=random A=acceleration S=special X=obstacles B=BFS U=undo P=replay");
    printf("> ");
    if (!fgets(line, sizeof line, stdin)) return 0;
    for (char *p = line; *p; ++p) switch (toupper((unsigned char)*p)) {
        /* 选做1、2、3、4：独立模式入口开始，默认均关闭。 */
        case 'R': g->random_food = 1; break; case 'A': g->acceleration = 1; break;
        case 'S': g->special_food = 1; break; case 'X': g->obstacle_mode = 1; break;
        /* 选做1、2、3、4：入口结束。选做6、7、8：入口开始。 */
        case 'B': g->auto_mode = 1; break; case 'U': g->undo_mode = 1; break;
        case 'P': g->replay_mode = 1; break; default: break;
        /* 选做6、7、8：入口结束。 */
    }
    /* 选做1：种子设置开始。回放从记录读取种子，无需另问。 */
    if (g->random_food && !g->replay_mode) {
        printf("Random seed (0..%u, Enter = 1): ", UINT_MAX);
        if (!fgets(line, sizeof line, stdin)) return 0;
        line[strcspn(line, "\r\n")] = '\0';
        if (*line && !parse_uint(line, &g->seed)) { puts("Invalid random seed."); return 0; }
    }
    /* 选做1：种子设置结束。 */
    return 1;
}

/*
 * 十七、运行一局。初始化、选择模式、进入实时循环、结算存档，最后统一释放资源。
 * 地图加载失败不进入循环；每次从菜单开始游戏都会重新加载相同地图初态。
 */
static int play_one(const char *path) {
    Game g; char why[256]; History history = {0}; TurnList turns = {0};
    if (!load_map(path, &g, why, sizeof why)) { printf("Map error: %s\n", why); return 0; }
    if (!offer_optional_modes(&g)) { free_game(&g); return 0; }
    /* 选做6：回放入口开始；参数完全由记录恢复，不采用此次菜单中的其他开关。 */
    if (g.replay_mode) { free_game(&g); return replay_game(path); }
    /* 选做6：回放入口结束。选做4：重新开始时重建相同障碍物开始。 */
    if (g.obstacle_mode && !setup_obstacles(&g)) {
        puts("Could not allocate/place three obstacles."); free_game(&g); return 0;
    }
    /* 选做4：重建结束。选做6：初始化记录开始。 */
    init_record(&turns, &g);
    /* 选做6：初始化记录结束。 */
#ifndef _WIN32
    enable_terminal();
#endif
    draw_game(&g);
    int has_turn = 0;
    Direction requested = g.direction;
    unsigned long long deadline = now_ms() + (unsigned int)current_interval(&g);
    while (g.status == GAME_RUNNING || g.status == GAME_PAUSED) {
        /* 输入可提前到达，但只有单调时钟达到 deadline 才能移动。
         * 间隔内只接收首个合法转向，非法键与反向键不占转向名额。
         */
        unsigned long long now = now_ms();
        int wait = g.status == GAME_PAUSED ? 30 : now >= deadline ? 0 : (int)(deadline - now);
        int key = read_key_wait(wait);
        now = now_ms();
        if (key >= 0) {
            int c = toupper((unsigned char)key);
            if (c == 'Q') { g.status = GAME_QUIT; g.reason = END_QUIT; break; }
            if (c == 'P') {
                g.status = g.status == GAME_PAUSED ? GAME_RUNNING : GAME_PAUSED;
                has_turn = 0; /* 暂停不接受或保留方向，恢复后等一个完整间隔。 */
                deadline = now + (unsigned int)current_interval(&g);
                draw_game(&g); continue;
            }
            /* 选做8：撤销入口开始。恢复后立即进入下一轮，不在本轮重走。 */
            if (g.status == GAME_RUNNING && c == 'U' && g.undo_mode) {
                int result = undo_step(&history, &g);
                if (result == 1) {
                    /* 删除撤销分支的未来转向，避免新旧分支混入同一回放。 */
                    while (turns.count && turns.items[turns.count - 1].step > g.steps) --turns.count;
                    has_turn = 0;
                    deadline = now_ms() + (unsigned int)current_interval(&g);
                }
                draw_game(&g);
                if (result == 0) puts("Nothing to undo.");
                else if (result < 0) puts("Undo failed: out of memory; state unchanged.");
                /* 只有成功撤销才重新等待；空栈或失败不能阻挡已到期的正常移动。 */
                if (result == 1) continue;
            }
            /* 选做8：撤销入口结束。暂停或自动模式下手动方向不起作用。 */
            if (g.status == GAME_RUNNING && !g.auto_mode && !has_turn) {
                int ok;
                Direction d = direction_from_char((char)c, &ok);
                if (ok && d != g.direction && !is_opposite(g.direction, d)) {
                    requested = d; has_turn = 1;
                }
            }
        }
        if (g.status == GAME_PAUSED || now < deadline) continue;
        /* 选做7：自动控制开始。无路可达与分配失败使用不同结束原因。 */
        if (g.auto_mode) {
            int found = bfs_direction(&g, &requested);
            if (found <= 0) { g.status = GAME_LOST; g.reason = found < 0 ? END_MEMORY : END_NO_PATH; }
            else step_game(&g, 1, requested, g.undo_mode ? &history : NULL, &turns);
        } else {
            /* 选做7：自动控制结束。选做8仅在启用时传入历史指针。 */
            step_game(&g, has_turn, requested, g.undo_mode ? &history : NULL, &turns);
        }
        has_turn = 0;
        /* 选做2：更新后按新食物数计算间隔，加速只影响后续时间步。 */
        deadline = now_ms() + (unsigned int)current_interval(&g);
        draw_game(&g);
    }
    settle_screen(&g);
    /* 选做5、6：保存排行榜和可校验回放开始，失败仅提示并继续清理。 */
    save_score(&g); save_replay(&turns, &g);
    /* 选做5、6：保存结束。 */
#ifndef _WIN32
    restore_terminal();
#endif
    free(turns.items); free_history(&history); free_game(&g);
    return 1;
}

/*
 * 十八、程序入口与主菜单。循环显示菜单，直到选择退出或标准输入结束。
 * 每次从菜单开始都创建新的一局，重开不会继承上一局的分数、蛇身或模式选择。
 */
int main(void) {
    for(;;){
        /* 用一行缓冲区读取菜单选择，不要求玩家输入名称，也不需要命令行参数。 */
        char line[32]; int choice=0;
        /* 选做5：菜单排行榜显示入口开始，每次显示菜单时重新读取前五名。 */
        puts("\n=== Snake ==="); show_scores();
        /*
         * 选做5：菜单排行榜显示入口结束。
         * 必做的开始和退出入口之外，增加选做6的最近一局回放入口。
         */
        puts("1. Start game\n2. Replay last game\n3. Exit"); printf("> ");
        /* 输入结束时正常退出；不是整数则重新显示菜单，不使用未初始化的 choice。 */
        if(!fgets(line,sizeof line,stdin))return 0;
        if(sscanf(line,"%d",&choice)!=1)continue;
        /* 选择 1 从固定地图开始新游戏；play_one 完成清理后返回这里。 */
        if(choice==1)play_one(MAP_PATH);
        /* 选做6：主菜单回放入口开始，选择 2 自动读取最近一次保存的操作记录。 */
        else if(choice==2)replay_game(MAP_PATH);
        /*
         * 选做6：主菜单回放入口结束。
         * 选择 3 结束进程；其他整数没有匹配分支，会直接进入下一轮菜单。
         */
        else if(choice==3)return 0;
    }
}