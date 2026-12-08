# 호퍼 밸브 전동 구동 — 2026-11-27

## 적용 범위와 사용법

현재 레벨 `/Game/ProcessPlant_20261111_LowPoly/L_ProcessPlant_LowPoly_1111`에 저장했다. OpenCL 시뮬레이션의 공급 A–F, 공용 칭량 호퍼, 수취 호퍼 배출 밸브 총 8개가 대상이다.

- 기존 GUI의 열기/닫기는 목표 각도 90°/0°를 요청한다. 즉시 사라지는 원판으로 통로를 여는 방식은 사용하지 않는다.
- 회전축은 액터의 로컬 축이 아니라 **월드 X축**이다. 원판 중심은 고정한다. Blender SI 좌표와 Unreal 좌표의 Y 반사를 반영하여 UE 시각 회전은 -X 방향으로 적용한다.
- 원판 접촉 계산과 회전 운동 방정식은 OpenCL에서 수행한다. 액터 트랜스폼은 그 결과의 표시값이다. Unreal Chaos를 추가로 겹쳐 계산하지 않는다.
- GUI에 실제 각도, 동작/완전 열림/완전 닫힘/과부하 상태, 구동·접촉 토크, 소비전력과 누적 에너지를 노출한다. 실제 끝 위치에 도달하기 전에 명령을 완료로 판정하지 않는다.
- 에디터에서 `PowderPlantTest` 계열 공정 시험 액터를 선택하고 **Plant → Valve Drive**를 수정한다. `Powered Valves`, `Valve Power Fraction`, 소형/대형의 `Torque Nm`, `Electrical W`, `Travel Seconds`가 있다. 설정 변경은 `ResetSimulation` 또는 PIE 재시작 시 적용한다.
- `Valve Power Fraction=0`이면 구동 전원 없음, `1`이면 정격 공급이다. 이 값은 전압의 물리적인 비율이나 밸브 개방률이 아니라, 가용 토크/전력의 시험 배율이다. 구동 중 개별 전원 시험은 코어 `set_plant_valve_power()` API로 가능하다.
- 과부하 보호가 작동하면 같은 방향 명령을 반복해 강제로 관통시키지 않는다. 반대 방향 명령으로 부하를 풀거나 초기화한다. 코어 API의 전원 차단/복구도 보호 상태를 초기화한다.
- 물리 시간을 사용한다. 11초 스트로크는 0.01배속 환경에서 약 1,100초의 실제 시간이 필요하다. 시뮬레이션 일시정지 중에는 밸브도 정지한다.
- 입자 입력 CSV는 수정하지 않았다. 현재 HEAD의 파일은 A/B 각 100개(총 200개), 반지름 2 mm다. 저장된 액터의 이전 Particle Count 20,000 표시와 달리 실제 초기화는 CSV를 읽는다. 24개 검증용 데이터를 운영 레벨에 저장하지 않는다.

## 조사한 구동기와 기본값

공식 제조사 [Valpes ER PLUS 제품 사양](https://www.valpes.com/products-electric-actuators/er-plus/)을 2026-11-27에 확인했다. 이 제품군은 90° 전동 액추에이터이며 저전압 모델의 공급 범위는 DC 12–48 V다. 24 V DC를 시험 공급 전압으로 선택했다.

| 적용 | 참조 제품 | 정격 토크 | 정격 전력 | 90° 사양 시간 |
|---|---|---:|---:|---:|
| 공급 A–F, 공용 칭량 | ER10.X0B.G00 | 10 Nm | 15 W | 11 s |
| 수취 배출 | ER100.90B.G00 | 100 Nm | 45 W | 24 s |

이는 상용 제품에 근거한 **시험용 선정**이며 모든 설비에 통용되는 표준값은 아니다. 원본 메시의 `PneumaticActuator` 명칭은 실제 공압 부품을 뜻하지만, 이번 계산은 요청한 전동 구동기로 치환한 모델이다. 실제 설치 구동기를 동정하거나 해당 장비에 필요한 토크를 산정한 결과는 아니다. 제조사의 토크 제한·고장 피드백·90° 스토퍼 개념을 참고했으나 보호 지연이나 내부 제어기를 복제한 것은 아니다.

## 계산과 결합

1. 각 입자와 가까운 밸브만 원판의 유한 두께 원통 형상으로 접촉을 검사한다. 현재 각도로 원판을 회전시켜 거리와 접촉 법선을 구한다.
2. 겹침에 대한 스프링/감쇠 법선력과 제한된 접선 마찰력을 계산한다. 입자에 적용한 힘의 반작용을 같은 접촉 위치에서 `-r × F`로 집계하여 축의 X방향 부하 토크로 사용한다. 양면에서 서로 다른 팔을 누르는 힘도 각각 집계한다.
3. `I × 각가속도 = 구동 토크 + 접촉 토크 + 시험 외력 토크`를 적분한다. 구동기는 정격 토크와 기계 출력 제한을 넘을 수 없으며, 목표 각도·각속도에 따른 제어를 사용한다. 부하가 크면 느려지고, 한계를 넘으면 멈출 수 있다.
4. 무전원 시 유한한 감속기 유지 토크가 작용한다. 이를 넘는 힘에 대해 무한 강성 고정으로 취급하지 않는다. 0°/90°에는 기계적 스토퍼를 둔다.
5. 속도가 거의 0이고 구동 토크가 포화한 상태가 2초의 물리 시간 지속되면 과부하 보호로 구동을 끈다.
6. 유동 저항은 요청한 열림/닫힘 값이 아니라 실제 각도로 계산한다. 투영 개구율 `1-cos(theta)`와 시험 오리피스 손실을 기존 압력망에 연결한다. 닫히는 중에도 실제 틈에 맞는 유동이 유지된다.
7. 기존 입자/고정 벽/혼합기 계산은 유지한다. 숨김 렌더 모드도 이 원판의 물리 접촉을 제거하지 않는다. 큰 형상 데이터 전체를 매번 전송하지 않고 제어·유동 값만 갱신한다.

## 실측되지 않은 가정과 한계

- 반영 관성 0.1/1 kg·m², 접촉 강성 5,000 N/m, 감쇠비 0.7, 기계 효율 0.35, 무부하 소비전력 비율 20%, 보호 지연 2초, 오리피스 Cd 0.62는 시험 가정이다. 소비전력/에너지는 이 가정으로 계산한 추정값이다.
- 밸브는 명목 반경 22/139 mm, 두께 6 mm의 밀봉 원판으로 근사한다. 표시 메시의 틈과 공차, 축 허브, 시트의 탄성·마모, 실제 감속기 백래시·발열·듀티 제한은 정밀 해석하지 않는다.
- 접촉은 유한 강성의 부드러운 접촉 모델이다. 현재 입자와 dt에 대한 안정성 조건을 시작 시 검사하며, 원판 관통이 입자 반지름의 80%를 넘으면 오류로 중단한다. 이 중단은 정상적인 기계 과부하 트립과 구분한다.
- 부분 개방 유동은 1D 압력망의 근사 저항이다. 3D 난류, 비대칭 압력에 의한 유체 토크, 실제 펌프 곡선은 이번 작업 범위에서 검증하지 않았다. 수취부 개방에 따른 압력 완화도 조절 경계조건의 근사다.
- 동작 확인은 소수 입자 및 제어 회귀 시험 범위다. 대규모 입자의 전체 공정에서의 끼임 해소, 정량 투입 정확도, 자동 공정의 긴 시간 운전, 실제 장비 성능은 보장하지 않는다. 서서히 닫히는 만큼 추가 배출량이 생기므로 기존 순간 차단을 전제로 한 정량 보정은 다시 교정해야 한다.

## 검증

- UE 5.8 Development Editor 빌드 성공.
- `ProcessUI.Control.PoweredValves`, `Protocol`, `StopSequence`, `ProcessUI.ReadOnly.MappingAndFreshness` 자동 테스트 4개 통과. 진행 중 닫힘을 완료로 처리하지 않는지, 느린 물리 시간에 맞춰 대기하는지, 과부하 실패를 확인한다.
- 기존 압력/밸브 코어 회귀 시험 통과.
- `plant_actuator_tests`: 실제 OpenCL로 무전원, 유한한 90° 스트로크, 반대 명령, 구동 중 전원 차단, 토크 포화와 보호 정지, 원판 양면 입자 반력, 실제 개구율과 유량 단조성을 확인한다. 전체 스트로크 시험은 계산 비용을 줄이기 위해 입자 반지름 10 mm / dt 0.25 ms / 강성 1,000 N/m를 사용하고, 양면 접촉은 운영 반지름 2 mm / dt 10 μs / 강성 5,000 N/m 조건도 별도로 확인한다.
- 입자 두 개의 끼임 시험에는 의도적으로 약한 0.001 Nm 모터를 사용한다. 10 Nm 정격 모터가 입자 두 개에 멈춘다는 뜻이 아니다. 정격 모터의 트립은 별도 20 Nm 반대 시험 부하로 확인한다.
- 현재 운영 CSV의 200개 입자로도 초기 구동을 확인했다. dt=10 μs, 반지름 2 mm, 8개 모두 닫힌 상태와 오류 없음을 확인했다. 이는 초기 기동 시험으로, 전체 공정 시험은 아니다. `production_start_validation.json` 참조.
- 에디터 실제 GUI에서 24개 입자로 공급 A 열기 → 중간 각도 확인 → 닫기를 실행한다. 월드 X축만 회전, 중심 고정, 원판 표시 유지, 다른 7개 닫힘, 입자 수 보존을 확인한다. 결과는 `play_validation.json`에 기록한다.

재현: `Scripts/check_powered_valves_play.py`는 에디터 Python 시험용이다. 현재 revision 1125 데이터를 참조하여 `Intermediate/Valve1127Data`에 24개 시험 입력을 생성하고, 검증 후 원래 데이터 디렉터리를 자동 복원한다. 코어 시험은 `plant_actuator_tests <프로젝트>/SourceAssets/PlantRevision1125/Simulation`으로 실행한다.

## L_ProcessPlant_LowPoly_1111 수동 개폐 1단계

### 데이터와 독립 구동기

대상 맵의 저장된 DataDirectory와 Scripts/setup_plant_revision1125.py는 모두 `SourceAssets/PlantRevision1125/Simulation`을 지정한다. 같은 위치의 runtime.plant와 manifest.json을 갱신했다. runtime.routes의 셀 주소와 원래 장입 CSV는 유지한다. 생성 파일 SHA-256은 `c75ff9b0e681c02f3ef95845f7365aeae941705bd0bd0f3d77f2b906e1d07fcd`다.

| 위치 | ID | 게이트 인덱스 | 확인한 대응 |
|---|---|---|---|
| 공급 A~F 출구 | V101A~F | 0~5 | 기존 분기별 출구 |
| WH-101 출구 | VT | 6 | 기존 ASSUMED_VT_MovingGate |
| RH-201 출구 및 MX-301 입구 | BV272 | 7 | 동일한 물리 밸브와 명령 대상 |
| WH-101 상부 입구 | V102A~F | 8~13 | 각 공급 연결부 말단에 있는 독립 원판 |
| RH-201 입구 | BV122 | 14 | WH-101 → RH-201 가로 이송관의 별도 원판. BV272 기준 시험값 적용 |
| MX-301 출구 | 해당 없음 | — | 확인된 별도 구동기 없음 |

### 형상과 구동 사양

원본은 `SourceAssets/PlantRevision1125/Plant.fbx`다. 가동 V102의 원판 반경은 약 21.5 mm, 반두께는 1.7 mm다. 여섯 원판의 중심과 부호 있는 축은 manifest.json의 manual_valve_geometry에 기록했다. 각 원판에 속한 188개 고정 삼각형을 원본 충돌 트리와 최적화 트리 양쪽에서 제외했다. 공급 연결부 공기도 해당 분기의 V102를 통과한다.

BV122_210_Disc의 중심은 (2.170, 0, 2.682) m, 반경은 59.5 mm, 반두께는 2 mm다. BV122_211_Shaft는 수직이고, 닫힘 표식은 축 기준 −Y, 열림 표식은 +X에 있다. +Z축 기준 양의 90°로 연다. 열린 FBX의 원판은 XZ면에 있고 닫힌 원판은 YZ면에서 +X 이송관을 막는다. BV122Inspection/README.md에서 전후 내경 122 mm를 확인했다. 이 원판은 기존 충돌 트리에 없었으며 밸브 시트와 두 몸체는 보존했다.

V101과 V102A~F는 같은 속도와 전력 설정을 사용한다. 기본 시험값은 90° 전행정 5.5해석초와 30W다. PowderPlantTest 액터의 `Plant → Valve Drive`에서 소형 밸브 기준값을 바꾸면 두 구동기에 함께 적용된다. V102의 축 토크는 `WHInletTorqueNm`로 별도 설정하며 기본값은 10 N·m다. 개폐 완료는 실제 축 위치로 판단하며 하중에 따라 동작 시간이 달라질 수 있다.

BV122의 기본 설정은 `BV272 기준 시험값`이다. 대상 Actor의 `Plant → Valve Drive → BV122 → BV272 기준 시험값`에서 90° 공칭 전행정 시간(RHInletTravelSeconds, 24해석초), 구동 토크(RHInletTorqueNm, 100 N·m), 정격 전력(RHInletElectricalW, 45 W)을 각각 변경할 수 있다. 세 설정은 다음 초기화 시 BV122 전용 구동 프로필에 적용되며 BV272의 설정과 독립적이다. 대상 레벨의 15개 레코드에서 BV122는 인덱스 14로 등록되어 수동 운전과 전체 정지 확인 대상에 포함된다. 자동 수취 이송은 BV122의 열기 요청이 작업자에게 적용되고 실제 열림 끝 위치와 보호 정상 상태가 확인된 뒤 WH-101 출구를 연다. 24해석초는 구동 속도 산정에 사용하며 끝 위치 판정은 실제 각도와 각속도를 사용한다.

### 생성과 명령 경로

- Blender 백그라운드에서 Scripts/export_manual_valve_geometry.py를 실행하면 프로젝트 FBX에서 원판·축·위치 표식을 SI 단위로 내보낸다.
- 기존 revision 1125의 8개 파일과 같은 runtime.routes/manifest.json이 있는 디렉터리에 대해 `python Scripts/pack_manual_valves.py --directory <디렉터리>`로 V102를 생성하고, 이어 `python Scripts/pack_manual_valves.py --directory <디렉터리> --receiver-inlet`로 BV122를 포함한다. 입력 원판을 찾지 못하거나 두 충돌 트리의 원판 삼각형 수가 다르면 생성을 중단한다. 원본 Blender 물리 내보내기부터 다시 생성하는 경우 build_plant_revision1125.py도 같은 변환을 호출한다.
- 웹과 언리얼 위젯은 ProcessControlService를 통해 같은 장비 ID로 요청한다. PowderPlantTest의 작업자 메일박스에서 대상 비트를 소비하고, 해석기의 각도에서 원판 충돌·개구와 해당 분기 유량을 계산한다. 확정 스냅샷이 두 UI와 3D 변환의 입력이다.
- 공급과 비우기는 해당 V102의 열림을 확인한다. 수취 이송은 BV122의 열림을 확인한 뒤 WH 출구를 열고, 이송 뒤 WH 출구와 BV122를 차례로 닫는다. 전체 정지 대상은 로드·등록된 구동기에서 계산한다.

### 이 단계의 변경 파일

- 형상 내보내기·생성은 Scripts/export_manual_valve_geometry.py, pack_manual_valves.py, build_plant_revision1125.py, build_plant_runtime.py, build_plant_hybrid.py에 있다. 생성물은 SourceAssets/PlantRevision1125/Simulation/runtime.plant와 manifest.json이다.
- PowderCore의 granular.hpp, plant.hpp, plant_empty.hpp, plant_pressure.hpp, granular.cpp와 granular_valves_cl.inc가 장치 목록·구동·입자 접촉·기류를 담당한다.
- Unreal의 PowderPlantTest.h/.cpp, PlantSimulationSnapshot.h, PlantSupplyPressureTelemetry.cpp, ProcessPlantBinding.h, ProcessControlTypes.h/.cpp, ProcessControlService.cpp, ProcessAutoTypes.h, ProcessAutoRun.cpp, ProcessBatchRecovery.cpp가 요청, 적용, 자동 공급·복구와 정지 경로에 해당한다.
- Unreal의 ProcessOperatingReadout.cpp, ProcessControlUI.h/.cpp, ProcessWebSnapshot.cpp, ProcessWebCommands.cpp와 Tools/ProcessWeb/public의 app.mjs, manual.mjs, commands.mjs, protocol.mjs, styles.css가 선택 장비의 명령 및 상태를 표시한다.

### 네 작업 후 통합 검증

1. 0입자에서 V101 여섯 개, V102 여섯 개, VT, BV122, 공유 BV272의 양방향 개폐를 확인한다. 요청·중간 각도·실제 끝 위치·보호 상태를 웹, 언리얼 2D 및 3D와 대조한다. 전체 정지 15/15, 계산 재개·재접속 후 취소된 명령 미발행도 확인한다.
2. 실제 GPU 입자 시험은 D 2개 장입·목표 1개, D → WH-101로 한정한다. WH 출구는 닫아 둔다. 입자가 V102D 앞에 있을 때 V102D의 실제 닫힘 이후 신규 통과 ID가 0개인지 확인한다. 재개방 후 WH-101에 1개 확정, D 상류 1개, 연결부 잔류 0개를 같은 입자 ID로 대조한다.

**1단계 구현 완료 / 실행 미검증.** BV122 기본 설정, 15개 밸브 등록, 전체 정지 대상과 WH-101 출구 개방 조건을 정적으로 대조했다. 빌드·자동 시험·모의 브라우저·GPU PIE·화면 캡처는 네 작업 완료 후 통합 검증에서 진행한다.
