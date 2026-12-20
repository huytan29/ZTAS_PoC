# GNU Make entry point for macOS and Windows.
# Windows recipes run natively through cmd.exe, so invoke `make build` from CMD.

ifeq ($(OS),Windows_NT)

SHELL := cmd.exe
.SHELLFLAGS := /C
PLATFORM := windows
EXE := .exe
BUILD_DIR := build\$(PLATFORM)
ZTAS_BIN := $(BUILD_DIR)\ztas$(EXE)
PROVISION_BIN := $(BUILD_DIR)\provision_devices$(EXE)
SCENARIO_TEST_BIN := $(BUILD_DIR)\ztas_scenario_test$(EXE)
CADDY_BIN ?= C:\Tools\Caddy\caddy.exe
HTTPS_HOST ?= ztas.ptit
ZTAS_SERVER_IP ?=
ZTAS_DNS_MODE ?=
VCPKG_DIR := $(CURDIR)\.vcpkg

.PHONY: test-documents test-auto help bootstrap-vcpkg configure build provision scenario-test docker-ready opa-up opa-logs env https-proxy deploy deploy-https deploy-https-configured run-configured client-installers client-bundle run demo logs stop down clean

help:
	@echo make build      Bootstrap vcpkg, download C++ libraries and build ZTAS
	@echo make provision Build and issue keys for registered devices
	@echo make scenario-test Run the five thesis scenarios against OPA and save JSON report
	@echo make opa-up     Start OPA (Docker Desktop must already be running)
	@echo make run        Build and start ZTAS over HTTP for an isolated lab
	@echo make deploy-https Run HTTPS bootstrap; use ZTAS_SERVER_IP=x.x.x.x when needed
	@echo make deploy      One-command Windows Server deployment (run elevated CMD)
	@echo make client-installers ZTAS_SERVER_IP=x.x.x.x: create one-click client installer folder
	@echo make logs       Follow today's audit log
	@echo make stop       Stop ztas.exe started for this PoC
	@echo make down       Stop ZTAS and OPA

bootstrap-vcpkg:
	@call scripts\bootstrap-vcpkg-windows.cmd

configure: bootstrap-vcpkg
	@powershell -NoProfile -Command "$$state = '$(BUILD_DIR)\CMakeFiles'; $$system = Get-ChildItem -Path $$state -Filter CMakeSystem.cmake -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1; $$expected = '$(VCPKG_DIR)'.Replace('\','/'); if ($$system -and ((Get-Content $$system.FullName -Raw) -notlike ('*' + $$expected + '*'))) { Write-Output '[ERROR] CMake cache cu tro den toolchain khac. Hay kiem tra build\windows truoc khi doi ten hoac xoa thu muc nay.'; exit 1 }"
	@call scripts\configure-windows-build.cmd "$(VCPKG_DIR)"

build: configure
	@cmake --build --preset $(PLATFORM) --parallel

provision: build
	@"$(PROVISION_BIN)" policies\devices.json data\device_credentials.json runtime\devices

test-documents: build
	@py -3 tests\document_unit_integration.py "$(ZTAS_BIN)"

test-auto: build
	@py -3 tests\automation_test.py --binary "$(SCENARIO_TEST_BIN)"

scenario-test: build opa-up
	@"$(SCENARIO_TEST_BIN)" 127.0.0.1 "runtime\test-reports\scenario-report.json"

docker-ready:
	@docker info >nul 2>&1 || (echo Docker Engine chua san sang. Hay mo Docker Desktop roi chay lai. & exit /b 1)

opa-up: docker-ready
	@docker compose up -d --force-recreate opa
	@powershell -NoProfile -Command "$$ready = $$false; foreach ($$attempt in 1..10) { try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 http://127.0.0.1:8181/health | Out-Null; $$ready = $$true; break } catch { Start-Sleep -Seconds 1 } }; if (-not $$ready) { exit 1 }"
	@echo OPA da san sang tai http://127.0.0.1:8181.

opa-logs:
	@docker compose logs -f opa

env:
	@if not exist runtime mkdir runtime
	@if not exist runtime\ztas.env powershell -NoProfile -Command "$$bytes = New-Object byte[] 32; [System.Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($$bytes); [System.IO.File]::WriteAllText('runtime/ztas.env', 'APP_TOKEN_SECRET=' + [System.BitConverter]::ToString($$bytes).Replace('-', '').ToLowerInvariant())"

https-proxy: ZTAS_HTTPS_PORT ?= 8443
https-proxy:
	@if not exist "$(CADDY_BIN)" (echo Khong tim thay Caddy tai "$(CADDY_BIN)". Hay cai Caddy mot lan truoc khi chay make run. & exit /b 1)
	@if not exist runtime mkdir runtime
	@powershell -NoProfile -Command "$$template = Get-Content 'deploy\Caddyfile.https.local.example' -Raw; $$config = $$template.Replace('ztas.ptit', '$(HTTPS_HOST)').Replace(':8443 {', ':$(ZTAS_HTTPS_PORT) {'); $$configPath = Join-Path (Resolve-Path 'runtime') 'Caddyfile'; $$sameConfig = (Test-Path $$configPath) -and ((Get-Content $$configPath -Raw) -eq $$config); $$pidFile = 'runtime\caddy.pid'; $$running = $$false; if (Test-Path $$pidFile) { $$caddyId = Get-Content $$pidFile; $$process = Get-Process -Id $$caddyId -ErrorAction SilentlyContinue; if ($$process -and $$process.ProcessName -eq 'caddy') { if ($$sameConfig) { $$running = $$true } else { Stop-Process -Id $$process.Id -ErrorAction Stop; Wait-Process -Id $$process.Id -Timeout 5 -ErrorAction SilentlyContinue } } else { Remove-Item $$pidFile -Force } }; if (-not $$running) { [System.IO.File]::WriteAllText($$configPath, $$config); $$process = Start-Process -FilePath '$(CADDY_BIN)' -ArgumentList @('run','--config',$$configPath,'--adapter','caddyfile') -WorkingDirectory '.' -RedirectStandardOutput 'runtime\caddy.stdout.log' -RedirectStandardError 'runtime\caddy.stderr.log' -PassThru; $$process.Id | Set-Content $$pidFile; Start-Sleep -Milliseconds 800; if (-not (Get-Process -Id $$process.Id -ErrorAction SilentlyContinue)) { Get-Content 'runtime\caddy.stderr.log' -Tail 5; throw 'Caddy khong khoi dong. Xem runtime\caddy.stderr.log' } }; Set-Content 'runtime\https-port.txt' '$(ZTAS_HTTPS_PORT)'"

deploy-https:
	@powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-with-https-port-windows.ps1 -Make "$(MAKE)" -Target deploy-https-configured -ServerIp "$(ZTAS_SERVER_IP)"

deploy-https-configured:
	@call scripts\deploy-https-windows.cmd "$(ZTAS_SERVER_IP)"

deploy:
	@call scripts\deploy-server-windows.cmd

client-installers:
	@call scripts\create-client-bundle-windows.cmd "$(ZTAS_SERVER_IP)" "$(ZTAS_DNS_MODE)"

client-bundle: client-installers

run: run-configured

run-configured: provision opa-up env
	@powershell -NoProfile -Command "$$pidFile = 'runtime\caddy.pid'; if (Test-Path $$pidFile) { $$caddyId = Get-Content $$pidFile; $$process = Get-Process -Id $$caddyId -ErrorAction SilentlyContinue; if ($$process -and $$process.ProcessName -eq 'caddy') { throw 'Caddy cu dang chay. Chay make stop truoc khi chuyen sang HTTP.' } }"
	@powershell -NoProfile -Command "$$running = $$false; try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 http://127.0.0.1:8020/health | Out-Null; $$running = $$true } catch {}; if ($$running) { throw 'Cong 8020 dang duoc su dung. Dung phien ZTAS cu truoc khi chay HTTP.' } else { $$line = Get-Content 'runtime/ztas.env' | Where-Object { $$_ -like 'APP_TOKEN_SECRET=*' } | Select-Object -First 1; if (-not $$line) { throw 'Khong tim thay APP_TOKEN_SECRET trong runtime/ztas.env' }; $$env:APP_TOKEN_SECRET = $$line.Substring('APP_TOKEN_SECRET='.Length); $$env:ZTAS_BIND_ADDRESS = '0.0.0.0'; $$env:ZTAS_SECURE_COOKIES = 'false'; $$env:ZTAS_TRUST_LOOPBACK_PROXY = 'false'; $$env:ZTAS_PORT = '8020'; Start-Process -FilePath '$(ZTAS_BIN)' -WorkingDirectory '.' -RedirectStandardOutput 'runtime/ztas.stdout.log' -RedirectStandardError 'runtime/ztas.stderr.log'; Start-Sleep -Milliseconds 500; try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 http://127.0.0.1:8020/health | Out-Null } catch { throw 'ZTAS khong khoi dong. Xem runtime/ztas.stderr.log' } }"
	@powershell -NoProfile -Command "$$ip = & scripts\detect-server-ip-windows.ps1; if ($$LASTEXITCODE -ne 0 -or -not $$ip) { Write-Output 'Khong tim duoc IPv4 LAN. Hay kiem tra ket noi mang.'; exit 0 }; $$url = 'http://' + $$ip + ':8020/'; Write-Output ('Dia chi cho server va may khach: ' + $$url); Start-Process $$url"

demo: run
	@powershell -NoProfile -Command "New-Item -ItemType Directory -Force data\logs | Out-Null; $$file = 'data/logs/' + (Get-Date -Format yyyy-MM-dd) + '.jsonl'; New-Item -ItemType File -Force $$file | Out-Null; Get-Content -Tail 30 -Wait $$file"

logs:
	@powershell -NoProfile -Command "New-Item -ItemType Directory -Force data\logs | Out-Null; $$file = 'data/logs/' + (Get-Date -Format yyyy-MM-dd) + '.jsonl'; New-Item -ItemType File -Force $$file | Out-Null; Get-Content -Tail 30 -Wait $$file"

stop:
	@powershell -NoProfile -Command "$$pidFile = 'runtime\caddy.pid'; if (Test-Path $$pidFile) { $$caddyId = Get-Content $$pidFile; $$process = Get-Process -Id $$caddyId -ErrorAction SilentlyContinue; if ($$process -and $$process.ProcessName -eq 'caddy') { Stop-Process -Id $$caddyId -Force }; Remove-Item $$pidFile -Force }"
	@taskkill /F /IM ztas.exe >nul 2>&1 || echo ZTAS khong chay.

down: stop
	@docker compose down

clean:
	@cmake --build $(BUILD_DIR) --config RelWithDebInfo --target clean

else

SHELL := /bin/sh
ifeq ($(shell uname -s),Linux)
PLATFORM := linux
else
PLATFORM := macos
endif
EXE :=
BUILD_DIR := build/$(PLATFORM)
ZTAS_BIN := $(BUILD_DIR)/ztas$(EXE)
PROVISION_BIN := $(BUILD_DIR)/provision_devices$(EXE)
SCENARIO_TEST_BIN := $(BUILD_DIR)/ztas_scenario_test$(EXE)
POC_URL := http://localhost:8020
INTERNAL_ZTAS_URL := http://127.0.0.1:8020
CADDY_BIN ?= caddy
HTTPS_HOST ?= ztas.ptit
ZTAS_OPEN_BROWSER ?= 1
ZTAS_SERVER_IP ?=
ZTAS_DNS_MODE ?=
VCPKG_DIR := $(CURDIR)/.vcpkg
ifeq ($(PLATFORM),linux)
VCPKG_TARGET_TRIPLET ?= $(if $(filter aarch64 arm64,$(shell uname -m)),arm64-linux,x64-linux)
else
VCPKG_TARGET_TRIPLET ?= $(if $(filter arm64 aarch64,$(shell uname -m)),arm64-osx,x64-osx)
endif

.PHONY: test-documents test-auto help bootstrap-vcpkg configure build provision scenario-test docker-ready opa-up opa-logs env caddy-ready http-ready https-proxy deploy-https client-installers client-bundle client-pkg run demo logs stop down clean

help:
	@echo "make build      Bootstrap vcpkg, download C++ libraries and build ZTAS"
	@echo "make provision Build and issue keys for registered devices"
	@echo "make scenario-test Run the five thesis scenarios against OPA and save JSON report"
	@echo "make opa-up     Start OPA (Docker Engine must already be running)"
	@echo "make run        Build and start ZTAS over HTTP for an isolated lab"
	@echo "make deploy-https: detect LAN IP and set up HTTPS on macOS or Linux"
	@echo "make client-installers ZTAS_SERVER_IP=x.x.x.x: create one-click client installer folder"
	@echo "make client-pkg ZTAS_SERVER_IP=x.x.x.x: build macOS PKG on this Mac"
	@echo "make logs       Follow today's audit log"
	@echo "make stop       Stop the ZTAS process started by make"
	@echo "make down       Stop ZTAS and OPA"

bootstrap-vcpkg:
	@if [ ! -x "$(VCPKG_DIR)/vcpkg" ]; then \
		command -v git >/dev/null 2>&1 || { echo "Can Git de tai vcpkg."; exit 1; }; \
		if [ ! -d "$(VCPKG_DIR)" ]; then git clone https://github.com/microsoft/vcpkg "$(VCPKG_DIR)"; fi; \
		"$(VCPKG_DIR)/bootstrap-vcpkg.sh" -disableMetrics; \
	else echo "vcpkg da san sang."; fi

configure: bootstrap-vcpkg
	@cmake --preset $(PLATFORM) -DCMAKE_TOOLCHAIN_FILE="$(VCPKG_DIR)/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET="$(VCPKG_TARGET_TRIPLET)"

build: configure
	@cmake --build --preset $(PLATFORM) --parallel

provision: build
	@$(PROVISION_BIN) policies/devices.json data/device_credentials.json runtime/devices

test-documents: build
	@python3 tests/document_unit_integration.py "$(ZTAS_BIN)"

test-auto: build
	@python3 tests/automation_test.py --binary "$(SCENARIO_TEST_BIN)"

scenario-test: build opa-up
	@$(SCENARIO_TEST_BIN) 127.0.0.1 "runtime/test-reports/scenario-report.json"

docker-ready:
	@docker info >/dev/null 2>&1 || { echo "Docker Engine chua san sang. Hay khoi dong Docker Engine roi chay lai."; exit 1; }

opa-up: docker-ready
	@docker compose up -d --force-recreate opa
	@attempt=1; while [ $$attempt -le 10 ]; do \
		curl -fsS http://127.0.0.1:8181/health >/dev/null 2>&1 && break; \
		sleep 1; attempt=$$((attempt + 1)); \
	done; \
	if ! curl -fsS http://127.0.0.1:8181/health >/dev/null 2>&1; then \
		echo "OPA khoi dong that bai. Log OPA:"; docker compose logs --tail=80 opa || true; exit 1; \
	fi; \
	echo "OPA da san sang tai http://127.0.0.1:8181."

opa-logs:
	@docker compose logs -f opa

env:
	@mkdir -p runtime
	@if [ ! -f runtime/ztas.env ]; then \
		umask 077; printf 'APP_TOKEN_SECRET=' > runtime/ztas.env; openssl rand -hex 32 >> runtime/ztas.env; \
		echo "Da tao APP_TOKEN_SECRET rieng cho moi truong demo."; \
	fi

caddy-ready:
	@command -v "$(CADDY_BIN)" >/dev/null 2>&1 || { \
		echo "Khong tim thay Caddy: $(CADDY_BIN)."; \
		if [ "$(PLATFORM)" = macos ]; then echo "Tren macOS: brew install caddy"; \
		else echo "Cai Caddy cho Linux truoc khi chay make run."; fi; exit 1; \
	}

https-proxy: caddy-ready
	@mkdir -p runtime
	@sed 's/ztas\.ptit/$(HTTPS_HOST)/g' deploy/Caddyfile.https.local.example > runtime/Caddyfile
	@if [ -f runtime/caddy.pid ] && kill -0 "$$(cat runtime/caddy.pid)" 2>/dev/null; then \
		echo "Caddy da chay (PID $$(cat runtime/caddy.pid))."; \
	else \
		nohup "$(CADDY_BIN)" run --config "$$(pwd)/runtime/Caddyfile" --adapter caddyfile > runtime/caddy.stdout.log 2> runtime/caddy.stderr.log < /dev/null & \
		echo $$! > runtime/caddy.pid; \
		sleep 1; \
		if ! kill -0 "$$(cat runtime/caddy.pid)" 2>/dev/null; then echo "Caddy khong khoi dong. Xem runtime/caddy.stderr.log"; exit 1; fi; \
	fi

deploy-https:
	@sh scripts/deploy-https-unix.sh "$(ZTAS_SERVER_IP)"

client-installers:
	@sh scripts/create-client-bundle-macos.sh "$(ZTAS_SERVER_IP)" "$(ZTAS_DNS_MODE)"

client-bundle: client-installers

client-pkg:
	@sh scripts/build-client-pkg-macos.sh

http-ready:
	@if [ -f runtime/caddy.pid ]; then \
		caddy_pid=$$(cat runtime/caddy.pid); \
		case "$$caddy_pid" in ''|*[!0-9]*) echo "PID Caddy khong hop le. Kiem tra runtime/caddy.pid."; exit 1;; esac; \
		if kill -0 "$$caddy_pid" 2>/dev/null; then \
			echo "Caddy cu dang chay (PID $$caddy_pid). Chay make stop truoc khi chuyen sang HTTP."; exit 1; \
		fi; \
	fi

run: http-ready
	@$(MAKE) --no-print-directory provision opa-up env
	@set -e; \
	if [ -f runtime/ztas.pid ] && kill -0 "$$(cat runtime/ztas.pid)" 2>/dev/null; then \
		kill "$$(cat runtime/ztas.pid)"; sleep 1; \
	fi; \
	if curl -fsS $(INTERNAL_ZTAS_URL)/health >/dev/null 2>&1; then \
		echo "Cong 8020 dang duoc su dung. Dung phien ZTAS cu truoc khi chay HTTP."; exit 1; \
	else \
		set -a; . runtime/ztas.env; set +a; \
		export ZTAS_BIND_ADDRESS=0.0.0.0; \
		export ZTAS_SECURE_COOKIES=false; \
		export ZTAS_TRUST_LOOPBACK_PROXY=false; \
		export ZTAS_PORT=8020; \
		nohup "$(ZTAS_BIN)" > runtime/ztas.stdout.log 2>&1 < /dev/null & \
		echo $$! > runtime/ztas.pid; \
		attempt=1; \
		until curl -fsS $(INTERNAL_ZTAS_URL)/health >/dev/null 2>&1; do \
			if [ $$attempt -ge 10 ] || ! kill -0 "$$(cat runtime/ztas.pid)" 2>/dev/null; then \
				echo "ZTAS khong khoi dong. Xem runtime/ztas.stdout.log"; exit 1; \
			fi; \
			sleep 1; attempt=$$((attempt + 1)); \
		done; \
		echo "Da khoi dong ZTAS (PID $$(cat runtime/ztas.pid))."; \
	fi
	@if [ "$(PLATFORM)" = macos ]; then \
		interface=$$(/sbin/route -n get default 2>/dev/null | awk '/interface:/{print $$2; exit}'); \
		server_ip=$$(ipconfig getifaddr "$$interface" 2>/dev/null || true); \
	else server_ip=$$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($$i=="src") {print $$(i+1); exit}}'); fi; \
	if [ -n "$$server_ip" ]; then \
		url="http://$$server_ip:8020/"; echo "Dia chi cho server va may khach: $$url"; \
	else echo "Khong tu tim duoc IP LAN; hay kiem tra IP cua server."; exit 0; fi; \
	if [ "$(ZTAS_OPEN_BROWSER)" = 1 ]; then \
		if [ "$(PLATFORM)" = macos ]; then open "$$url" || true; \
		elif [ -n "$$DISPLAY$$WAYLAND_DISPLAY" ] && command -v xdg-open >/dev/null 2>&1; then xdg-open "$$url" || true; fi; \
	fi

demo: run
	@log_file="data/logs/$$(date +%F).jsonl"; mkdir -p data/logs; touch "$$log_file"; tail -n 30 -f "$$log_file"

logs:
	@log_file="data/logs/$$(date +%F).jsonl"; mkdir -p data/logs; touch "$$log_file"; tail -n 30 -f "$$log_file"

stop:
	@if [ -f runtime/caddy.pid ] && kill -0 "$$(cat runtime/caddy.pid)" 2>/dev/null; then \
		kill "$$(cat runtime/caddy.pid)"; echo "Da dung Caddy."; \
	fi
	@rm -f runtime/caddy.pid
	@if [ -f runtime/ztas.pid ] && kill -0 "$$(cat runtime/ztas.pid)" 2>/dev/null; then \
		kill "$$(cat runtime/ztas.pid)"; echo "Da dung ZTAS."; \
	else \
		echo "ZTAS khong chay nen qua make."; \
	fi
	@rm -f runtime/ztas.pid

down: stop
	@docker compose down

clean:
	@cmake --build $(BUILD_DIR) --target clean

endif
