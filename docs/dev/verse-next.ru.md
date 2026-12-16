# VaRest 2 и Verse в UE6

17 декабря 2026 года, Linux Development, [ue6-main, 8c550612d0b4](https://github.com/EpicGames/UnrealEngine/commit/8c550612d0b46732436a612bab768486ff220838). Для ссылок на исходники Epic нужен доступ к репозиторию Unreal Engine.

**Из C++ уже можно передать ответ VaRest в Verse и получить результат обратно.** Прямой вызов собственного C++ метода из Verse пока закрыт для обычного плагина. Эксперимент находится в [Tools/verse](../../Tools/verse/) и не добавляет зависимостей от Verse в UE 5.9.

## Что запустили

| Проверка | Что установили |
|---|---|
| Штатная программа VerseCmd | [Контракт](../../Tools/verse/VaRestVerseLab/Source/VaRestVerseLab/Verse/VaRestLab/Relay.native.verse) и [сценарий](../../Tools/verse/Smoke.verse) выполняются в виртуальной машине. Неизвестный запрос, незавершённый или ошибочный ответ и отсутствующий уровень игрока не дают успешный профиль. |
| [VaRestVerseProbe](../../Tools/verse/Host/VaRestLabProbe.h) и локальный Relay | Вызов через `TVerseFunction` вернул 42. [C++ сервис демо](../../Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayOperations.h) получил профиль Alex Demo уровня 27 по HTTP, повторил запрос после 503 и получил 200 со второй попытки. Отменённая операция осталась отменённой. Verse принял результат и отклонил подмену уровня на 0. |
| Генерация Verse Native Interface (VNI) | UBT принял модуль с `SetupVerse("/ufna.dev", VerseScope.PublicUser)` и типами на чистом Verse. Отдельная проба с одним `Echo<native>` получила V3593. |
| [VerseRelayServer](../../Tools/verse/VerseRelay/) | Сборка и линковка Linux Development прошли с VaRestHttp, VaRestJson и VaRestVerseLab. Повторная генерация VNI с итоговым контрактом прошла. На общем участке VaRestHttp и VaRestJson заменили устаревшие вызовы логирования и конструкторы строк. |

Для контроля самой виртуальной машины прогнали 42 штатных скрипта из `Engine/Source/Programs/VerseCmd/Tests`. Все 58 сценариев прошли проверки по меткам `<versecmd-test>`. В этот прогон не входили Editor, подготовка игровых ресурсов и запуск серверной карты.

Программа запускает HTTP вне транзакции AutoRTFM. Она обслуживает очередь задач, дожидается результата и передаёт значения в скрипт VerseCmd по пути `/user@localhost`. Проверка пакета `/ufna.dev` в серверном проекте выполняется отдельно. Скрипт не получает сетевые объекты, токены или указатели. В игре обработку очереди обеспечивает движок.

## Почему убрали объявления native

В проекте с VNI компилятор требует расширение `.native.verse`. Само расширение не даёт прав на `<native>`. Компилятор отклонил все 16 исходных объявлений с ошибкой `V3593` о доступе к `epic_internal`. Замена PublicUser на PublicAPI результат не изменила. Области видимости описаны в [ModuleRules](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Programs/UnrealBuildTool/Configuration/Rules/ModuleRules.cs#L47), проверка выполняется в [компиляторе Verse](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Runtime/VerseCompiler/Private/uLang/Semantics/SemanticScope.cpp#L853).

Поэтому сетевые операции, таймауты, повторы и отмена остаются в C++. Verse получает снимок результата. Следующий шаг для игры — проверить вызов обработчика публичного модуля при завершении запроса в запущенной игровой сессии, в том числе при смене мира и уничтожении получателя. Прямая команда из Verse в VaRest потребует доступного сторонним расширениям механизма привязки.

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
