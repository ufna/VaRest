# VaRest 2 и Verse. Первый рабочий эксперимент

16 декабря 2026 года / эксперимент для обычного проекта Unreal Engine / VaRest-93s

Сервис получения профиля работает на C++ в Relay. Отдельный модуль с исходниками Verse подготовлен для проверки в проекте UE6. В UE 5.9 основной плагин не зависит от Verse.

## Что удалось проверить

[20 ноября Epic уточнила план UE6](https://www.unrealengine.com/news/an-update-on-blueprints-and-the-path-to-ue6). Уже для Early Access заявлены Verse и Scene Graph без Blueprints и Actor Gameplay Framework. [Ветка ue6-main](https://github.com/EpicGames/UnrealEngine/tree/ue6-main) доступна участникам репозитория Epic. На момент проверки её вершина — [8c550612d0b4 от 11 декабря](https://github.com/EpicGames/UnrealEngine/commit/8c550612d0b46732436a612bab768486ff220838). Это исходники разработки. В этом проходе собирались только модули для UE 5.9.

[Дескриптор](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Runtime/Projects/Public/PluginDescriptor.h#L113) предусматривает VersePath, VerseScope и bCanContainVerse. [Правила VNI](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Programs/UnrealBuildTool/System/VNIExecution.cs#L227) проверяют доступность на сервере и [фазу загрузки](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Programs/UnrealBuildTool/System/VNIExecution.cs#L560). У VaRestHttp и VaRestJson стоит PreDefault. Для пробы нужен отдельный Runtime-модуль с Default и серверной сборкой. Настройки [SetupVerse](https://github.com/EpicGames/UnrealEngine/blob/8c550612d0b46732436a612bab768486ff220838/Engine/Source/Programs/UnrealBuildTool/Configuration/Rules/ModuleRules.cs#L1740) и AutoRTFM локализуем в нём.

Пример VerseJSON внутри движка ещё не доказывает, что сторонний плагин вправе экспортировать произвольные native-вызовы. [Fortnite WebAPI](https://dev.epicgames.com/documentation/en-us/fortnite/verse-api/unrealenginedotcom/webapi) рассчитан на настроенный сервис. Поддержку UEFN, произвольных URL из Verse и стабильный ABI пока не заявляем.

## Контракт для пробы

| Граница | Ответственность |
| --- | --- |
| Сеанс игры | Создаёт сервис на время симуляции. В UE5 таким владельцем служит GameInstance. В UE6 проверить создание и остановку без Actor и GameMode. |
| Операция игры | Запрашивает GetPlayerProfile для текущего игрока. Сервис, путь, токены, лимиты и правила повторов задаются на стороне C++. |
| Данные | Результат содержит displayName, level и online либо типизированную ошибку, HTTP-статус при наличии и признак возможности повтора. Сырые заголовки, UObject, сокеты, SDP и пароли не пересекают границу. |
| Асинхронность | Каждой операции соответствует идентификатор с поколением сеанса. На игровом потоке один владелец выбирает терминальный исход. Поздний ответ после отмены отбрасывается. При остановке снимаются подписки и отменяются активные дескрипторы. |
| Эффекты | Начинать сетевой обмен после успешной проверки условий. Откат выражения Verse не отменяет уже принятый сервером запрос. Доставку PUT из очереди отделить от факта локальной записи. |

## Как проверить модуль

[Лабораторный модуль](../../Tools/verse/VaRestVerseLab/) живёт отдельно от основного плагина. Он использует `SetupVerse("/ufna.dev", VerseScope.PublicAPI)`, фазу Default и встроенный генератор VNI. Имена генерируемых файлов и сигнатуры нужно подтвердить реальным запуском генератора на указанной ревизии UE6. Эксперимент не входит в исходный пакет UE5.

1. В изолированном C++ проекте UE6 с поддержкой Verse подготовить новую папку командой `python3 -IB Tools/verse/prepare.py /tmp/new-verse-plugins --engine /path/to/UE6/Engine`. В ней появятся VaRest с HTTP и JSON, а также VaRestVerseLab. Проверка сверяет объявленные функции с C++ и наличие VerseCompilerCmd. Без параметра `--engine` можно проверить только состав исходников.
2. Добавить эти два каталога в Plugins проекта, включить оба плагина и собрать Editor и Server по правилам выбранной ветки. Проверить генерацию VNI для `/ufna.dev/VaRestLab` и доступность импорта из игрового кода. Первой проверкой служит `Echo(42)`.
3. Запустить `python3 -IB Demo/relay.py serve` на той же машине. Из асинхронной точки входа симуляции вызвать `Smoke()`. Функция открывает один локальный сеанс, запрашивает профиль, проверяет повтор 503 → 200 и отменяет запрос к /slow. Ожидается true. При завершении сеанса незаконченные операции отменяются.
4. Проверить отмену ожидающей задачи через `race`, остановку симуляции и новый запуск. В игровом модуле привязывать экземпляр сервиса к симуляции. Текущий эксперимент допускает ровно один сеанс на модуль и работает только на игровом потоке с локальным анонимным Relay. Он запрещает сетевые действия внутри транзакции AutoRTFM.

[Общий C++ сервис](../../Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayOperations.h) проверен в UE 5.9 тестом `VaRest.Relay.SessionBoundary`. Он ограничивает число активных дескрипторов, проверяет обязательные поля, сохраняет валидное значение online=false, завершает запрос ровно один раз и отвергает устаревшие дескрипторы. Тест использует виртуальные часы и подменный транспорт. Это проверка C++ части. Установленный UE 5.9 не содержит `Engine/Binaries/Linux/VerseCompilerCmd`, поэтому генерация, загрузка UE6 и вызовы из Verse остаются открытыми.

Пример опирается на [VerseSimulation](https://github.com/EpicGames/UnrealEngine/tree/8c550612d0b46732436a612bab768486ff220838/Engine/Plugins/Verse/VerseSimulation/Source/VerseSimulation) и [документацию Epic по native](https://dev.epicgames.com/documentation/fortnite/verse-glossary?lang=en-US). Доступ к исходникам Epic требуется отдельно.
