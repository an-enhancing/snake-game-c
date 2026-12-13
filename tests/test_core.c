/* 核心与扩展功能回归：直接包含正式源码并改名原 main，从内存状态核对实际结果。
 * 运行目录使用独立的 tests/run；异常地图和成绩、回放均只写入该临时目录。 */
#define main snake_app_main
#include "../snake.c"
#undef main

static int passed=0, failed=0;
#define CHECK(name, cond) do { if(cond) { ++passed; printf("PASS %s\n",name); } else { ++failed; printf("FAIL %s (line %d)\n",name,__LINE__); } } while(0)
static Game fresh(void) { Game g; char why[512]; if(!load_map("maps/training.snake",&g,why,sizeof why)){puts(why);exit(2);} return g; }
static void tick(Game *g) { step_game(g,0,g->direction,NULL,NULL); }
static void turn(Game *g,Direction d) { step_game(g,1,d,NULL,NULL); }
static void write_text(const char *path,const char *text) { FILE *f=fopen(path,"wb");if(!f)exit(3);fputs(text,f);fclose(f); }
static void parser_case(const char *name,const char *header,const char *config,const char *ld,const char *coords,const char *food,const char *row,int expected) {
 char text[4096],why[512]; Game g;
 snprintf(text,sizeof text,"%s\n%s\n%s\n%s\n%s\n%s\nW1E7W1\nW1E7W1\nW1E7W1\nW1E7W1\nW1E7W1\nW9\n",header,config,ld,coords,food,row);
 write_text("fixture.snake",text); int ok=load_map("fixture.snake",&g,why,sizeof why); CHECK(name,ok==expected); if(ok) free_game(&g);
}
int main(void) {
 Game g=fresh(); CHECK("map_original",g.width==9&&g.height==7&&g.goal==3&&g.interval_ms==300); free_game(&g);
 g=fresh();tick(&g);CHECK("core_forward_1",g.body[0].x==4&&g.body[1].x==3&&g.body[2].x==2&&g.length==3&&g.steps==1&&g.score==0);free_game(&g);
 g=fresh();tick(&g);tick(&g);CHECK("core_forward_2_eat",g.body[0].x==5&&g.body[3].x==2&&g.length==4&&g.score==10&&g.steps==2&&same_point(g.food,(Point){1,1}));free_game(&g);
 g=fresh();turn(&g,DIR_LEFT);CHECK("core_reverse_ignored",same_point(g.body[0],(Point){4,1})&&g.direction==DIR_RIGHT);free_game(&g);
 g=fresh();turn(&g,DIR_UP);CHECK("core_wall_collision",g.status==GAME_LOST&&g.steps==1&&g.direction==DIR_UP&&g.score==0&&same_point(g.body[0],(Point){3,1})&&g.length==3);free_game(&g);
 g=fresh();while(g.status==GAME_RUNNING)tick(&g);CHECK("core_right_until_collision",g.steps==5&&g.length==4&&g.score==10&&same_point(g.body[0],(Point){7,1}));free_game(&g);
 g=fresh();for(int i=0;i<3;i++)tick(&g);turn(&g,DIR_DOWN);for(int i=0;i<5;i++)turn(&g,DIR_LEFT);turn(&g,DIR_UP);turn(&g,DIR_RIGHT);CHECK("core_11_steps_win",g.steps==11&&g.status==GAME_WON&&g.normal_eaten==3&&g.score==30&&g.length==6&&same_point(g.body[0],(Point){2,1})&&g.food_type==FOOD_NONE);free_game(&g);
 for(int n=4;n<=5;n++){g=fresh();Point body[]={{2,2},{2,3},{3,3},{3,2},{4,2}};free(g.body);g.body=malloc(n*sizeof(Point));memcpy(g.body,body,n*sizeof(Point));g.length=g.initial_length=n;g.direction=DIR_UP;turn(&g,DIR_RIGHT);CHECK(n==4?"tail_vacated_allowed":"non_tail_collision",n==4?(g.status==GAME_RUNNING&&same_point(g.body[0],(Point){3,2})):(g.status==GAME_LOST&&same_point(g.body[0],(Point){2,2})));free_game(&g);}
 g=fresh();g.status=GAME_PAUSED;tick(&g);CHECK("paused_core_unchanged",g.steps==0&&same_point(g.body[0],(Point){3,1}));free_game(&g);
 g=fresh();g.body[0]=(Point){0,0};g.body[1]=(Point){1,0};g.body[2]=(Point){2,0};g.direction=DIR_LEFT;tick(&g);CHECK("out_of_bounds_collision",g.status==GAME_LOST&&g.steps==1&&same_point(g.body[0],(Point){0,0}));free_game(&g);
 memset(&g,0,sizeof g);g.width=7;g.height=5;g.goal=50;g.status=GAME_RUNNING;g.terrain=malloc(35);memset(g.terrain,'.',35);g.length=g.initial_length=34;g.body=malloc(34*sizeof(Point));for(int i=0;i<34;i++){int j=33-i,y=j/7,x=j%7;if(y%2)x=6-x;g.body[i]=(Point){x,y};}g.direction=DIR_RIGHT;g.food=(Point){6,4};g.food_type=FOOD_NORMAL;tick(&g);CHECK("full_board_win",g.status==GAME_WON&&g.length==35&&g.score==10&&g.food_type==FOOD_NONE);free_game(&g);
 parser_case("reject_extra_header_field","SNAKE 1 EXTRA","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_extra_config_field","SNAKE 1","9 7 3 300 EXTRA","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_extra_direction_field","SNAKE 1","9 7 3 300","3 D EXTRA","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_extra_food_field","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1 EXTRA","W9",0);
 parser_case("reject_invalid_rle","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W0E9",0);
 parser_case("reject_duplicate_body","SNAKE 1","9 7 3 300","3 D","3 1 2 1 3 1","5 1","W9",0);
 parser_case("reject_discontinuous_body","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 3","5 1","W9",0);
 parser_case("reject_food_on_wall","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","0 0","W9",0);
 parser_case("reject_food_on_body","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","2 1","W9",0);
 {char why[512];CHECK("reject_missing_map",!load_map("no_such_map.snake",&g,why,sizeof why));write_text("fixture.snake","SNAKE 1\n9 7 3 300\n");CHECK("reject_truncated_map",!load_map("fixture.snake",&g,why,sizeof why));}
 {FILE *f=fopen("long.snake","wb");fprintf(f,"SNAKE 1\n40 25 3 300\n160 A\n");for(int i=0;i<160;i++){int y=i/40,x=i%40;if(y%2)x=39-x;fprintf(f,"%d %d%s",x,y,i==159?"\n":" ");}fprintf(f,"0 4\n");for(int i=0;i<25;i++)fputs("E40\n",f);fclose(f);char why[512];int ok=load_map("long.snake",&g,why,sizeof why);CHECK("accept_valid_long_body_row",ok);if(ok)free_game(&g);else printf("  actual: %s\n",why);}
 g=fresh();History h={0};step_game(&g,0,DIR_RIGHT,&h,NULL);CHECK("undo_move_helper",undo_step(&h,&g)&&g.steps==0&&g.length==3&&same_point(g.body[0],(Point){3,1}));step_game(&g,0,DIR_RIGHT,&h,NULL);step_game(&g,0,DIR_RIGHT,&h,NULL);int ok=undo_step(&h,&g);CHECK("undo_growth_helper",ok&&g.steps==1&&g.length==3&&g.score==0&&same_point(g.food,(Point){5,1}));CHECK("undo_repeated_helper",undo_step(&h,&g)&&g.steps==0);CHECK("undo_empty_helper",!undo_step(&h,&g)&&g.steps==0);free_history(&h);free_game(&g);
 g=fresh();g.random_food=1;g.rng_state=42;Point seq[10];int legal=1;for(int i=0;i<10;i++){legal &= spawn_food(&g,FOOD_NORMAL)&&available_cell(&g,g.food.x,g.food.y);seq[i]=g.food;}g.rng_state=42;for(int i=0;i<10;i++){spawn_food(&g,FOOD_NORMAL);legal &= same_point(seq[i],g.food);}CHECK("random_legal_reproducible",legal);memset(g.terrain,'#',g.width*g.height);CHECK("random_no_space_terminates",!spawn_food(&g,FOOD_NORMAL));free_game(&g);
 g=fresh();g.acceleration=1;g.normal_eaten=2;CHECK("acceleration_20_ms",current_interval(&g)==280);g.normal_eaten=50;CHECK("acceleration_floor_100",current_interval(&g)==100);free_game(&g);
 g=fresh();g.goal=50;g.food_type=FOOD_SPECIAL;tick(&g);tick(&g);CHECK("special_food_score_growth",g.special_eaten==1&&g.normal_eaten==0&&g.score==20&&g.length==4);free_game(&g);
 g=fresh();g.food_type=FOOD_SPECIAL;g.food=(Point){7,5};g.food_age=SPECIAL_LIFE-1;tick(&g);CHECK("special_food_expires",g.food_type==FOOD_NORMAL&&g.food_age==0&&g.score==0);free_game(&g);
 g=fresh();ok=setup_obstacles(&g);int count=0,valid=ok;unsigned char saved[63];for(int i=0;i<63;i++){if(g.obstacles[i]){count++;Point p={i%9,i/9};valid &=g.terrain[i]=='.'&&!same_point(p,g.food)&&!body_contains_except_tail(&g,p,0);}}memcpy(saved,g.obstacles,63);setup_obstacles(&g);CHECK("obstacles_fixed_legal",valid&&count==3&&!memcmp(saved,g.obstacles,63));turn(&g,DIR_DOWN);CHECK("obstacle_clear_path",g.status==GAME_RUNNING);free_game(&g);g=fresh();setup_obstacles(&g);turn(&g,DIR_DOWN);turn(&g,DIR_LEFT);CHECK("obstacle_collision",g.status==GAME_LOST&&g.reason==END_OBSTACLE&&same_point(g.body[0],(Point){3,2}));free_game(&g);
 g=fresh();Direction d;CHECK("bfs_available_shortest",bfs_direction(&g,&d)&&d==DIR_RIGHT);memset(g.terrain,'#',63);g.body[0]=(Point){2,2};g.body[1]=(Point){2,3};g.body[2]=(Point){3,3};g.body=realloc(g.body,4*sizeof(Point));g.body[3]=(Point){3,2};g.length=4;g.food=(Point){4,2};g.direction=DIR_UP;Point floors[]={{2,2},{2,3},{3,3},{3,2},{4,2}};for(int i=0;i<5;i++)g.terrain[cell_index(&g,floors[i].x,floors[i].y)]='.';ok=bfs_direction(&g,&d);CHECK("bfs_blocks_entire_current_body",!ok);if(ok)printf("  actual: path through old tail; first direction=%c\n",direction_char(d));free_game(&g);

 {TurnList t;Game initial=fresh();char text[512];unsigned int hash=map_signature(&initial);free_game(&initial);
 snprintf(text,sizeof text,"SNAKE_REPLAY 2\nSEED 1\nMODES 0\nMAP %u\nRESULT 0 3 2 4 7 0 0\nTURNS 2\n2 S\n1 D\n",hash);
 write_text(REPLAY_PATH,text);int accepted=load_replay(&t);CHECK("replay_reject_out_of_order",!accepted);if(accepted)free(t.items);
 snprintf(text,sizeof text,"SNAKE_REPLAY 2\nSEED 1\nMODES 0\nMAP %u\nRESULT 0 3 2 4 7 0 0\nTURNS 2\n1 S\n1 D\n",hash);
 write_text(REPLAY_PATH,text);accepted=load_replay(&t);CHECK("replay_reject_duplicate_step",!accepted);if(accepted)free(t.items);
 snprintf(text,sizeof text,"SNAKE_REPLAY 2\nSEED 1\nMODES 0\nMAP %u\nRESULT 0 3 2 4 7 0 0\nTURNS 1\n1 Z\n",hash);
 write_text(REPLAY_PATH,text);CHECK("replay_reject_invalid_direction",!load_replay(&t));}

 g=fresh();TurnList records={0};init_record(&records,&g);step_game(&g,1,DIR_DOWN,NULL,&records);g.status=GAME_QUIT;g.reason=END_QUIT;save_replay(&records,&g);printf("ORIGINAL quit: score=%d length=%d steps=%d status=quit\n",g.score,g.length,g.steps);CHECK("replay_quit_one_step_matches",replay_game("maps/training.snake"));free(records.items);free_game(&g);
 {ScoreEntry e[5];remove(SCORE_PATH);g=fresh();g.score=20;g.normal_eaten=2;g.steps=10;save_score(&g);CHECK("scores_first_create",load_scores(e)==1&&e[0].score==20);for(int i=1;i<=6;i++){g.score=i*10;g.normal_eaten=i;save_score(&g);}int n=load_scores(e);CHECK("scores_top5_sorted",n==5&&e[0].score==60&&e[4].score==20);g.score=0;save_score(&g);CHECK("scores_low_score_excluded",load_scores(e)==5&&e[4].score==20);write_text(SCORE_PATH,"garbage\n");CHECK("scores_bad_file_safe",load_scores(e)==0);free_game(&g);}

 /* Additional regression cases after the first audit. */
 g=fresh();g.special_food=1;for(int i=0;i<3;i++)tick(&g);turn(&g,DIR_DOWN);for(int i=0;i<5;i++)turn(&g,DIR_LEFT);turn(&g,DIR_UP);turn(&g,DIR_RIGHT);
 CHECK("special_mode_original_map_usable",g.status==GAME_WON&&g.special_eaten==1&&g.normal_eaten==2&&g.score==40&&g.steps==11);free_game(&g);
 g=fresh();g.random_food=1;g.special_food=1;g.seed=73;History history={0};step_game(&g,0,DIR_RIGHT,&history,NULL);step_game(&g,0,DIR_RIGHT,&history,NULL);Point food=g.food;FoodType kind=g.food_type;unsigned int calls=g.rng_state;
 CHECK("undo_random_restores_state",undo_step(&history,&g)==1&&g.rng_state==0&&g.score==0&&g.length==3);step_game(&g,0,DIR_RIGHT,&history,NULL);
 CHECK("undo_random_redo_reproducible",same_point(food,g.food)&&kind==g.food_type&&calls==g.rng_state&&g.score==10);free_history(&history);free_game(&g);
 for(int mode=0;mode<4;mode++){
  g=fresh();TurnList r={0};if(mode==1){g.random_food=1;g.seed=39;g.acceleration=1;g.special_food=1;g.auto_mode=1;}if(mode==2){g.obstacle_mode=1;g.auto_mode=1;setup_obstacles(&g);}init_record(&r,&g);
  if(mode==3){g.status=GAME_QUIT;g.reason=END_QUIT;}
  while(g.status==GAME_RUNNING&&g.steps<200){Direction direction=g.direction;int found=g.auto_mode?bfs_direction(&g,&direction):1;if(found==1)step_game(&g,g.auto_mode,direction,NULL,&r);else{g.status=GAME_LOST;g.reason=found==0?END_NO_PATH:END_MEMORY;}}
  if(g.status==GAME_RUNNING){g.status=GAME_QUIT;g.reason=END_QUIT;}
  save_replay(&r,&g);char name[80];snprintf(name,sizeof name,"replay_roundtrip_mode_%d",mode);CHECK(name,replay_game("maps/training.snake"));free(r.items);free_game(&g);
 }
 g=fresh();TurnList branch={0};History branch_history={0};init_record(&branch,&g);step_game(&g,1,DIR_DOWN,&branch_history,&branch);undo_step(&branch_history,&g);while(branch.count&&branch.items[branch.count-1].step>g.steps)--branch.count;
 step_game(&g,0,DIR_RIGHT,&branch_history,&branch);g.status=GAME_QUIT;g.reason=END_QUIT;save_replay(&branch,&g);CHECK("replay_after_undo_branch",branch.count==0&&replay_game("maps/training.snake"));
 /* 修改记录中的地图指纹：语法合法，但实际重演必须拒绝。 */
 branch.info.map_hash++;save_replay(&branch,&g);CHECK("replay_reject_map_mismatch",!replay_game("maps/training.snake"));free(branch.items);free_history(&branch_history);free_game(&g);
 {TurnList t;write_text(REPLAY_PATH,"");CHECK("replay_reject_empty_file",!load_replay(&t));remove(REPLAY_PATH);CHECK("replay_reject_missing_file",!load_replay(&t));}
 for(int i=0;i<100;i++){g=fresh();for(int j=0;j<2;j++)tick(&g);free_game(&g);}CHECK("reopen_free_100_runs",1);

 /* 补齐格式范围、RLE 与语义边界。每项均生成临时输入，预期为拒绝并清理。 */
 parser_case("reject_unknown_version","SNAKE 2","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_width_low","SNAKE 1","6 7 3 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_width_high","SNAKE 1","41 7 3 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_height_low","SNAKE 1","9 4 3 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_goal_zero","SNAKE 1","9 7 0 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_interval_low","SNAKE 1","9 7 3 99","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_interval_high","SNAKE 1","9 7 3 1001","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_integer_overflow","SNAKE 1","999999999999999999999 7 3 300","3 D","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_direction_vs_neck","SNAKE 1","9 7 3 300","3 A","3 1 2 1 1 1","5 1","W9",0);
 parser_case("reject_body_on_wall","SNAKE 1","9 7 3 300","3 D","2 0 1 0 0 0","5 1","W9",0);
 parser_case("reject_coordinate_count","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1 0 0","5 1","W9",0);
 parser_case("reject_RLE_spaces","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W4 W5",0);
 parser_case("reject_RLE_unknown","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1","X9",0);
 parser_case("reject_RLE_short","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W8",0);
 parser_case("reject_RLE_long","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W10",0);
 parser_case("reject_RLE_overflow","SNAKE 1","9 7 3 300","3 D","3 1 2 1 1 1","5 1","W99999999999999999999999",0);
 /* BFS：用同一地图内存态设置一格障碍，最短绕行必须先向下；再封闭所有出口。 */
 g=fresh();g.obstacles=calloc(63,1);g.obstacles[cell_index(&g,4,1)]=1;
 CHECK("bfs_detours_around_obstacle",bfs_direction(&g,&d)==1&&d==DIR_DOWN);
 g.obstacles[cell_index(&g,3,2)]=1;
 CHECK("bfs_reports_unreachable",bfs_direction(&g,&d)==0);free_game(&g);
 /* 随机种子本身也应能跨新局重现；特殊食物仍使用同一套合法格选择器。 */
 Point seed_food[2];for(int i=0;i<2;i++){g=fresh();g.random_food=1;g.seed=12345;tick(&g);tick(&g);seed_food[i]=g.food;free_game(&g);}
 CHECK("random_new_games_same_seed",same_point(seed_food[0],seed_food[1]));
 g=fresh();g.special_food=1;tick(&g);tick(&g);CHECK("special_spawn_cell_legal",g.food_type==FOOD_SPECIAL&&available_cell(&g,g.food.x,g.food.y));free_game(&g);
 /* 用不存在的父目录模拟成绩文件无法写入：应提示，且内存状态不变。该项由资源测试补测。 */

 printf("RESULT passed=%d failed=%d\n",passed,failed);return failed?1:0;
}
