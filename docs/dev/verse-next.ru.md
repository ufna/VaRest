# VaRest 2 и Verse в UE6

17 декабря 2026 года, Linux Development, [ue6-main, 8c550612d0b4](https://github.com/EpicGames/UnrealEngine/commit/8c550612d0b46732436a612bab768486ff220838). Для ссылок на исходники Epic нужен доступ к репозиторию Unreal Engine.

**Из C++ уже можно передать ответ VaRest в Verse и получить результат обратно.** В отдельной лабораторной сборке проверили и обратный вызов из обычного скрипта Verse в C++. Объявить такую привязку в обычном публичном плагине пока нельзя. Эксперимент находится в [Tools/verse](../../Tools/verse/) и не добавляет зависимостей от Verse в UE 5.9.

## Что запустили

| Проверка | Что установили |
|---|---|
| Штатная программа VerseCmd | [Контракт](../../Tools/verse/VaRestVerseLab/Source/VaRestVerseLab/Verse/VaRestLab/Relay.native.verse) и [сценарий](../../Tools/verse/Smoke.verse) выполняются в виртуальной машине. Неизвестный запрос, незавершённый или ошибочный ответ и отсутствующий уровень игрока не дают успешный профиль. |
| [VaRestVerseProbe](../../Tools/verse/Host/VaRestLabProbe.h) и локальный Relay | Вызов через `TVerseFunction` вернул 42. [C++ сервис демо](../../Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayOperations.h) получил профиль Alex Demo уровня 27 по HTTP, повторил запрос после 503 и получил 200 со второй попытки. Отменённая операция осталась отменённой. Verse принял результат и отклонил подмену уровня на 0. |
| Генерация Verse Native Interface (VNI) | UBT принял модуль с `SetupVerse("/ufna.dev", VerseScope.PublicUser)` и типами на чистом Verse. Отдельная проба с одним `Echo<native>` получила V3593. |
| [VerseRelayServer](../../Tools/verse/VerseRelay/) | Сборка и линковка Linux Development прошли с VaRestHttp, VaRestJson и VaRestVerseLab. Повторная генерация VNI с итоговым контрактом прошла. На общем участке VaRestHttp и VaRestJson заменили устаревшие вызовы логирования и конструкторы строк. |
| [VerseRelayEditor](../../Tools/verse/VerseRelay/Source/VerseRelayEditor.Target.cs) в режиме игры | На карте Entry модуль дождался BeginPlay, получил профиль через Hub и повторно открыл карту. Ответ HTTP 200 пришёл после уничтожения актора. Его обработчик не вызвался. Во втором мире `Accept` из `/ufna.dev/VaRestLab` принял профиль уровня 27 и отклонил 0. |

Для контроля самой виртуальной машины прогнали 42 штатных скрипта из `Engine/Source/Programs/VerseCmd/Tests`. Все 58 сценариев прошли проверки по меткам `<versecmd-test>`. Игровой мир проверяли отдельно на Editor в режиме игры. Для запуска собранного сервера нужны подготовленные для него игровые ресурсы. Попытка запуска без них остановилась на загрузке стандартного материала до BeginPlay.

Программа запускает HTTP вне транзакции AutoRTFM. Она обслуживает очередь задач, дожидается результата и передаёт значения в скрипт VerseCmd по пути `/user@localhost`. Проверка пакета `/ufna.dev` в серверном проекте выполняется отдельно. Скрипт не получает сетевые объекты, токены или указатели. В игре обработку очереди обеспечивает движок.

## Почему убрали объявления native

В проекте с VNI компилятор требует расширение `.native.verse`. Само расширение не даёт прав на `<native>`. Компилятор отклонил 16 исходных объявлений с ошибкой `V3593`. Проверка с единственным объявлением `Echo` воспроизвела её без сетевого кода. Смена `PublicUser` на `PublicAPI` результат не изменила.

В [SemanticProgram.cpp](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Runtime/VerseCompiler/Private/uLang/Semantics/SemanticProgram.cpp#L995) компилятор задаёт самому атрибуту `native` доступ `EpicInternal`. [Проверка доступа](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Runtime/VerseCompiler/Private/uLang/Semantics/SemanticScope.cpp#L853-L857) пропускает пакеты `InternalUser` или код, который компилятор относит к Epic. Обычный пакет `/ufna.dev` с областью `PublicUser` под эти условия не подходит. Ограничение касается объявления собственной привязки. Вызовы уже опубликованных функций Verse по-прежнему доступны.

В [эксперименте Tyra](https://alexstevovich.com/writing/tyra-strategy-towards-unreal-engine-6) автору удалось вызвать собственный C++ из Verse с `InternalUser`. Epic [описывает этот режим](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Programs/UnrealBuildTool/Configuration/Rules/ModuleRules.cs#L47-L69) как внутренний. Основной эксперимент VaRest сохраняет `PublicUser`. Для сравнения собрали отдельный исполняемый файл с модулем `InternalUser`.

## Прямой вызов из Verse в C++ в отдельном эксперименте

17 декабря 2026 года. В Linux Development на `ue6-main` 8c550612d0b4 трижды прошёл [сценарий](../../Tools/verse/Native/Smoke.verse). Вызывающий скрипт работает с `PublicUser`. Только [модуль привязок](../../Tools/verse/Native/VaRestNativeLab/) использует `InternalUser`. Публичный импорт требует явного объявления `Relay<public> := module{}`. Убрать его и оставить только публичные функции недостаточно.

```verse
Profile := GetPlayerProfile()
Player := Profile.Await()
if (HasProfile(Player)?):
    Print(Player.Name)
```

[Класс запроса](../../Tools/verse/Native/Client.verse) возвращает типизированный `relay_reply` и позволяет отменить операцию через `Profile.Cancel()`. Скрипт создаёт команду внутри транзакции. Во время приостановки скрипта хост обслуживает очередь на игровом потоке за пределами транзакции. Результат передаётся по значению. В C++ между тактами нет ссылок на объекты VM.

- **Контроль компилятора.** Временная копия одного VNI-проекта принимает все десять объявлений при `InternalUser`. Смена только области модуля на `PublicUser` даёт десять ошибок V3593 на тех же строках.
- **Трафик.** За запуск локальный Relay увидел ровно четыре GET. Один вернул профиль Alex Demo уровня 27, два обратились к одному адресу повтора с ответами 503 и 200, ещё один дошёл до медленного обработчика. Для последнего Verse вызвал отмену во время ожидания.
- **Откат.** Запрос из неуспешной ветки не занял номер и не вышел в сеть. Отмена рабочего запроса внутри другой неуспешной ветки откатилась. Запрос, отменённый до первого такта, также не дошёл до сервера.

Это лабораторный хост на базе VerseCmd с одним скриптом, восемью слотами на запуск и фиксированным локальным сервисом. В нём нет игрового мира. Проверка смены карт выше относится к другому эксперименту. Привязка не входит в архивы плагина, проект Relay и Preview 2. Для выпуска нужен поддерживаемый Epic механизм регистрации сторонних привязок.

### Как повторить сравнение областей

Нужна отдельная копия движка с зависимостями, Linux SDK и свободным портом 18772. Не совмещайте обычный `--host` и `--native-host` в одном дереве. Оба режима создают программу с одинаковым именем. Укажите путь к этой копии в `UE_NATIVE`. Проверьте граф сборки перед компиляцией по правилам проекта.

На чистом Linux checkout этой ревизии для сборки понадобились две локальные коррекции путей внутри временной копии. В каталоге Verse модуля EpicGamesEngineRestricted поместили папку Network внутрь EpicGamesRestricted согласно импорту VerseSpatialMath и добавили объявление вложенных модулей с видимостью `epic_internal` для обоих. В каталоге Verse модуля VersePredicts переместили Predicts.native.verse в папку Predicts, чтобы пространство имён совпало с C++ реализацией. Без этих правок встретились V3587 и недопустимое пространство имён `verse::Verse.org`. Сами проверки прав компилятора не менялись. На другой ревизии сначала проверьте состояние исходников Epic.

```bash
python3 -IB Tools/verse/prepare.py --native-host --engine "$UE_NATIVE/Engine" "$RUN/NativePlugins"
bash "$UE_NATIVE/Engine/Build/BatchFiles/Linux/Build.sh" VaRestVerseProbe Linux Development
python3 -IB Tools/verse/check.py "$UE_NATIVE/Engine" --native
```

## Что известно о планах Epic

В [планах UE6 от 22 июня 2026 года](https://www.unrealengine.com/news/the-road-to-ue-6) Epic описывает вызовы C++ из Verse и транзакционную модель с возможностью отката. Ранний доступ к UE6 компания планирует на конец 2027 года. Срока открытия собственных `<native>` для сторонних пакетов в публикации нет. Epic не связывает в ней проверку `V3593` с конкретным техническим риском.

Для VaRest важен побочный эффект запроса. При откате игровой транзакции сервер уже мог принять запись. Поэтому C++ управляет отправкой, таймаутами, повторами и отменой. Verse получает значения из завершённой операции. При появлении публичной привязки первым кандидатом для проверки станет команда с идентификатором операции и однократной отправкой после подтверждения транзакции.

## Как повторить на Linux

Нужны две независимые временные копии указанной ветки с зависимостями Epic, Linux SDK и `Engine/Binaries/Linux/VerseCompilerCmd`. Задайте их корни в `UE_HOST` и `UE_SERVER`, а в `RUN` укажите рабочую папку вне репозитория. Все команды запускаются из VaRest. Перед сборкой проверьте граф UBT согласно [правилам проекта](../../AGENTS.md). Сборка затрагивает модули движка внутри временных копий.

### Виртуальная машина и HTTP

`--host` создаёт новый каталог `Engine/Source/Programs/VaRestLabHost` из локальных исходников VerseCmd и компонентов VaRestHttp и VaRestJson. У программы нет Engine, поэтому в эту копию не входят Hub и подсистемы движка. Проверка 17 декабря прошла со штатной строгостью компилятора, без подавления ошибок устаревших вызовов. Для `--live` освободите локальный порт 18772.

```bash
bash "$UE_HOST/Engine/Build/BatchFiles/Linux/Build.sh" VerseCmd Linux Development
python3 -IB Tools/verse/check.py "$UE_HOST/Engine"
python3 -IB Tools/verse/prepare.py --host --engine "$UE_HOST/Engine" "$RUN/HostPlugins"
bash "$UE_HOST/Engine/Build/BatchFiles/Linux/Build.sh" VaRestVerseProbe Linux Development
python3 -IB Tools/verse/check.py "$UE_HOST/Engine" --live
```

Штатный запуск должен вывести `VAREST_VERSE_RESULT PASS`. Запуск с сетью дополнительно требует `VAREST_VERSE_LIVE PASS` и `VAREST_VERSE_TICK PASS`. Второй маркер подтверждает один вызов на игровом потоке из FTSTicker и недоступность старых билетов после остановки сессии. Этот хост запускает VM без UWorld. Любая ошибка процесса, пропуск или повтор маркера завершает проверку с ошибкой. Обе программы подгружают исходники своих модулей Verse во время выполнения. Сохраняйте каталог программы до конца прогона.

### Проект с обычным сторонним плагином

```bash
python3 -IB Tools/verse/prepare.py --server --engine "$UE_SERVER/Engine" "$RUN/VerseRelay"
bash "$UE_SERVER/Engine/Build/BatchFiles/Linux/Build.sh" VerseRelayServer Linux Development \
  -Project="$RUN/VerseRelay/VerseRelay.uproject"
bash "$UE_SERVER/Engine/Build/BatchFiles/Linux/Build.sh" VerseCmd Linux Development
python3 -IB Tools/verse/check.py "$UE_SERVER/Engine" \
  --vni "$RUN/VerseRelay/Intermediate/Build/Linux/VerseRelayServer/VNI.vproject"
```

Проверка VNI сначала компилирует публичный пакет. Затем она добавляет одно объявление в отдельную временную копию, не меняя файлы проекта. При смене версии движка проверяйте вывод о доступе к native. Если компилятор примет объявление, нужно проверить сгенерированную привязку, линковку и реальный вызов из Verse.

### Игровой мир и жизненный цикл

Используйте копию `UE_SERVER` и проект, подготовленный с `--server`. Нужны данные движка из GitDependencies, в том числе карта Entry и ICU. Для лабораторного редактора включены Verse VM и AutoRTFM. Встроенный Chromium отключён. Вся логика HTTP остаётся в проекте Relay и общих модулях VaRest.

```bash
bash "$UE_SERVER/Engine/Build/BatchFiles/Linux/Build.sh" VerseRelayEditor Linux Development \
  -Project="$RUN/VerseRelay/VerseRelay.uproject"
python3 -IB Tools/verse/check.py "$UE_SERVER/Engine" --world "$RUN/VerseRelay/VerseRelay.uproject"
```

Команда открывает локальный сервер на 127.0.0.1:18772 и запускает Linux Editor с параметрами `-game -nullrhi -VaRestVerseWorld`. Пока старый актор жив, сервис удерживает ответ. Только запрос из нового мира разрешает его отправить. Сценарий требует два события `VAREST_WORLD_BEGIN Entry` и по одному сообщению об успешном переходе, HTTP и вызове Verse. Отмена проверяется в обоих мирах. Во время перехода C++ не хранит ссылок на объекты VM.

На проверенной ревизии UE6 режим `verse.ForceCompileFramework=1` приводит к проверке в `SolarisLoadCompilerModule.cpp:651`, исключающей пакеты PublicUser из сборки фреймворка. Лабораторный процесс передаёт `verse.ForceCompileFramework=0` через командную строку. Пакет остаётся PublicUser и компилируется при загрузке. Изменения исходников движка и привилегированный доступ Verse для этого не нужны.

Во время запуска на этой машине UE6 сообщает об ошибках двух собственных проверок в `LogFilterScopeTest.cpp` и `TextPropertyTest.cpp`. Они повторились в контрольном запуске без флага `-VaRestVerseWorld`. Код возврата процесса и результаты сценария проверяются отдельно.
