-- deploy/schema.sql —— MySQL 初始化脚本（在服务器上执行一次）
--
--   sudo apt install mysql-server libmysqlclient-dev
--   sudo service mysql start
--   sudo mysql < deploy/schema.sql
--
-- 账号密码不在本文件里写死：建好库表后自行创建账号，并把密码通过
-- 环境变量 NOVA_DB_PASS（或 --db-pass）传给服务，例如：
--   sudo mysql -e "CREATE USER 'nova'@'localhost' IDENTIFIED BY '换成你自己的密码';"
--   sudo mysql -e "GRANT ALL ON nova.* TO 'nova'@'localhost';"
--   export NOVA_DB_PASS='换成你自己的密码'

CREATE DATABASE IF NOT EXISTS nova
    DEFAULT CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;

USE nova;

-- uk_email 是「并发注册同一邮箱」的最后一道防线：
-- 应用层先查一次，数据库唯一键兜底，冲突时返回 1062 -> 409。
CREATE TABLE IF NOT EXISTS users (
    id            BIGINT       NOT NULL AUTO_INCREMENT,
    name          VARCHAR(64)  NOT NULL,
    email         VARCHAR(254) NOT NULL,
    salt          CHAR(32)     NOT NULL,
    password_hash CHAR(64)     NOT NULL,
    created_at    VARCHAR(64)  NOT NULL,
    PRIMARY KEY (id),
    UNIQUE KEY uk_email (email)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
