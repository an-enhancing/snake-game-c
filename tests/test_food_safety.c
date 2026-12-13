/* 食物安全回归：真实吃食物、随机序列、特殊食物和无安全空位。 */
#define main snake_app_main
#include "../snake.c"
#undef main

static int passed, failed;
#define CHECK(name, condition) do { \
    if (condition) { ++passed; printf("PASS %s\n", name); } \
    else { ++failed; printf("FAIL %s (line %d)\n", name, __LINE__); } \
} while (0)

static Game fresh(void) {
    Game g; char why[256];
    if (!load_map("maps/training.snake", &g, why, sizeof why)) { puts(why); exit(2); }
    if (!setup_obstacles(&g)) { free_game(&g); exit(2); }
    return g;
}

/* 独立检查当前食物：寻路能到，且存在两个未被墙、障碍或蛇身封住的邻格。 */
static int safe_food(const Game *g) {
    Direction direction;
    if (g->food_type == FOOD_NONE || bfs_direction(g, &direction) != 1) return 0;
    int exits = 0;
    for (int d = 0; d < 4; ++d) {
        Point p = moved_point(g->food, (Direction)d);
        if (inside(g, p.x, p.y) &&
            (available_cell(g, p.x, p.y) || same_point(p, g->body[0]))) ++exits;
    }
    return exits >= 2;
}

int main(void) {
    Game g = fresh();
    CHECK("initial_food_keeps_entry_and_exit", safe_food(&g));
    step_game(&g, 0, g.direction, NULL, NULL);
    step_game(&g, 0, g.direction, NULL, NULL);
    CHECK("second_food_avoids_1_1_pocket", g.normal_eaten == 1 &&
          !same_point(g.food, (Point){1, 1}) && safe_food(&g));
    printf("second_food=(%d,%d)\n", g.food.x, g.food.y);
    free_game(&g);

    /* 连续寻路到每份食物，并实际移动；不只检查生成函数返回的坐标。 */
    for (int special = 0; special <= 1; ++special) {
        int legal = 1;
        for (unsigned int seed = 0; seed <= 200; ++seed) {
            g = fresh(); g.random_food = seed != 0; g.seed = seed; g.special_food = special;
            while (g.status == GAME_RUNNING && g.steps < 200) {
                Direction d;
                if (g.food_age == 0 && !safe_food(&g)) { legal = 0; break; }
                if (bfs_direction(&g, &d) != 1) { legal = 0; break; }
                step_game(&g, 1, d, NULL, NULL);
            }
            if (g.status != GAME_WON || g.reason != END_GOAL || g.length != 6) {
                printf("seed=%u special=%d status=%d reason=%d steps=%d\n",
                       seed, special, g.status, g.reason, g.steps);
                legal = 0;
            }
            free_game(&g);
            if (!legal) break;
        }
        CHECK(special ? "201_fixed_and_random_special_games_win" : "201_fixed_and_random_normal_games_win", legal);
    }

    g = fresh();
    g.food_type = FOOD_SPECIAL; g.food = (Point){7, 5}; g.food_age = SPECIAL_LIFE - 1;
    step_game(&g, 0, g.direction, NULL, NULL);
    CHECK("expired_special_replacement_is_safe", g.food_type == FOOD_NORMAL &&
          g.food_age == 0 && safe_food(&g));
    free_game(&g);

    /* 在 (6,1) 竖起一堵墙：右侧有多个相邻空格，但与蛇头完全隔断。 */
    g = fresh();
    for (int y = 1; y < g.height - 1; ++y) g.obstacles[cell_index(&g, 6, y)] = 1;
    int legal = 1;
    g.random_food = 1;
    for (unsigned int seed = 1; seed <= 200; ++seed) {
        g.seed = seed; g.rng_state = 0;
        if (!spawn_food(&g, seed % 2 ? FOOD_SPECIAL : FOOD_NORMAL) ||
            g.food.x >= 6 || !safe_food(&g)) { legal = 0; break; }
    }
    CHECK("unreachable_region_never_receives_food", legal);
    free_game(&g);

    /* 除蛇和一个单入口空格以外全部封闭，不能退回生成危险食物或宣告胜利。 */
    g = fresh();
    memset(g.terrain, '#', (size_t)(g.width * g.height));
    for (int i = 0; i < g.length; ++i)
        g.terrain[cell_index(&g, g.body[i].x, g.body[i].y)] = '.';
    g.terrain[cell_index(&g, 4, 1)] = '.';
    CHECK("only_dead_end_returns_no_food", !spawn_food(&g, FOOD_NORMAL) && g.food_type == FOOD_NONE);
    finish_without_food(&g);
    CHECK("unsafe_space_is_not_full_board_win", g.status == GAME_LOST && g.reason == END_NO_PATH);
    g.terrain[cell_index(&g, 4, 1)] = '#';
    finish_without_food(&g);
    CHECK("truly_full_board_still_wins", g.status == GAME_WON && g.reason == END_FULL);
    free_game(&g);
    printf("FOOD SAFETY RESULT passed=%d failed=%d\n", passed, failed);
    return failed ? 1 : 0;
}
