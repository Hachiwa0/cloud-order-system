# 云仓优选 · 电商库存管理系统 —— 构建脚本
# 依赖: gcc, make, libmariadb-dev 或 libmysqlclient-dev (提供 mysql_config)
# 用法: make            构建到 bin/inventory
#       make clean      清理
#       make init-db    仅导入数据库(需 conf/app.conf 中配置的账号有建库权限)

CC      := cc
CFLAGS  := -std=c11 -O2 -Wall -Wextra -D_DEFAULT_SOURCE
MYSQLCF := $(shell mysql_config --cflags 2>/dev/null || pkg-config --cflags libmariadb)
MYSQLLB := $(shell mysql_config --libs 2>/dev/null || pkg-config --libs libmariadb)

SRC := $(wildcard src/*.c)
OBJ := $(patsubst src/%.c, build/%.o, $(SRC))
BIN := bin/inventory

# 构建指纹: 短 git hash, 编进二进制并随每个响应头(X-Build)输出,
# 部署脚本据此断言"线上跑的就是刚编的这个二进制"
GIT_ID := $(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)
BUILDSTAMP := $(shell date '+%Y%m%d%H%M%S')

.PHONY: all clean init-db

all: $(BIN)

build:
	mkdir -p build bin

.PHONY: FORCE
build/build_id.c: FORCE | build
	printf '/* 自动生成, 勿手改; 每次构建重写以强制重编 */\nconst char *BUILD_ID = "%s-%s";\n' '$(GIT_ID)' '$(BUILDSTAMP)' > $@

build/build_id.o: build/build_id.c | build
	$(CC) $(CFLAGS) -c $< -o $@

build/views.h: views/embed.awk $(wildcard views/*.html) | build
	awk -f $^ > $@

.DELETE_ON_ERROR:

build/%.o: src/%.c $(wildcard src/*.h) build/views.h | build
	$(CC) $(CFLAGS) -Ibuild $(MYSQLCF) -c $< -o $@

$(BIN): $(OBJ) build/build_id.o
	$(CC) -o $@ $(OBJ) build/build_id.o $(MYSQLLB) -lpthread
	@echo "构建完成: $(BIN) (build $(GIT_ID)-$(BUILDSTAMP))"

clean:
	rm -rf build bin

# 导入数据库结构+种子数据(--default-character-set 必须带, 否则中文会被
# 客户端默认字符集双重编码; 账号权限见 README 第 3 节)
init-db:
	mysql --default-character-set=utf8mb4 -h127.0.0.1 -uroot < db/schema.sql
	@echo "数据库已导入"
